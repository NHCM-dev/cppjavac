"""Differential source-to-class tests. Requires a JDK supporting --release 21."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


CASES = {
    "records": """
import java.lang.annotation.*;
@Retention(RetentionPolicy.RUNTIME)
@Target({ElementType.RECORD_COMPONENT, ElementType.FIELD, ElementType.METHOD, ElementType.PARAMETER})
@interface Mark {}
record Pair<T>(@Mark T first, long second) {
    Pair { second++; }
}
record Empty() {}
record Explicit(int x) {
    Explicit(int x) { this.x = x * 2; }
    public int x() { return x + 1; }
}
record Items(String... values) {}
record Overload(int n) {
    Overload(String n) { this(n.length()); }
    public boolean equals(String other) { return false; }
}
class Test {
    public static void main(String[] args) throws Exception {
        Pair<String> p = new Pair<>("hello", 2);
        System.out.println(p);
        System.out.println(p.first() + p.second());
        System.out.println(p.equals(new Pair<>("hello", 2)));
        System.out.println(p.hashCode());
        System.out.println(new Empty());
        System.out.println(new Explicit(3).x());
        System.out.println(new Items("a", "b").values().length);
        System.out.println(new Overload("hi").equals(new Overload(2)));
        Class<?> c = Pair.class;
        System.out.println(c.isRecord());
        System.out.println(c.getRecordComponents()[0].getGenericType());
        System.out.println(c.getRecordComponents()[0].isAnnotationPresent(Mark.class));
        System.out.println(c.getDeclaredField("first").isAnnotationPresent(Mark.class));
        System.out.println(c.getDeclaredMethod("first").isAnnotationPresent(Mark.class));
        System.out.println(c.getDeclaredConstructors()[0].getParameters()[0].getName());
        System.out.println(c.getDeclaredConstructors()[0].getParameters()[0].isAnnotationPresent(Mark.class));
    }
}
""",
    "sealed": """
sealed interface Value permits A, B {}
record A(int x) implements Value {}
final class B implements Value {}
sealed class Parent {}
final class Child extends Parent {}
class Test {
    static int read(Value value) {
        return switch(value) { case A a -> a.x(); case B b -> 0; };
    }
    public static void main(String[] args) {
        System.out.println(Value.class.isSealed());
        System.out.println(Value.class.getPermittedSubclasses().length);
        System.out.println(Parent.class.getPermittedSubclasses()[0].getName());
        System.out.println(read(new A(7)));
    }
}
""",
    "flow": """
class Test {
    static int calls;
    static Object get() { calls++; return "hi"; }
    public static void main(String[] args) {
        Object x = get();
        if (get() instanceof String s && !s.isEmpty()) System.out.println(s);
        System.out.println(calls);
        if (!(x instanceof String s)) return;
        System.out.println(s);
        System.out.println(x instanceof String t ? t : "no");
        System.out.println(x instanceof String u);
    }
}
""",
    "switch": """
enum Color { RED, BLUE }
class Test {
    public static void main(String[] args) {
        int n = switch(args.length) { case 0 -> 1; default -> 2; };
        System.out.println(n);
        System.out.println(switch(n) { case 1 -> "one"; default -> "other"; });
        long v = switch(n) { case 1 -> { int k = n + 2; yield k; } default -> 0L; };
        System.out.println(v);
        System.out.println(switch("FB") { case "Ea" -> 1; case "FB" -> 2; default -> 3; });
        Color color = Color.BLUE;
        System.out.println(switch(color) { case RED -> 1; case BLUE -> 2; });
        System.out.println(switch(n) { case 1: yield 5; default: yield 6; });
    }
}
""",
    "patterns": """
record Point(int x, int y) {}
record Box(Point point) {}
record Generic<T>(T value) {}
class Test {
    static String show(Object x) {
        return switch(x) {
            case null -> "null";
            case String s when s.length() > 1 -> s;
            case String s -> "short";
            case Box(Point(var x1, int y)) -> "point=" + (x1 + y);
            default -> "other";
        };
    }
    public static void main(String[] args) {
        Object x = "hi";
        System.out.println(switch(x) { case String s -> s; default -> "no"; });
        System.out.println(show(x));
        System.out.println(show(null));
        System.out.println(show("x"));
        System.out.println(show(new Box(new Point(2, 3))));
        System.out.println(show(new Box(null)));
        Generic<String> g = new Generic<>("hello");
        System.out.println(switch(g) { case Generic(var name) -> name.length(); });
        switch(x) {
            case String s: System.out.println(s); break;
            case Integer s: System.out.println(s); break;
            default: break;
        }
        switch(x) { case String s -> System.out.println(s); default -> {} }
    }
}
""",
}

REJECT = {
    "accessor": 'record Broken(int x) { public String x() { return "no"; } }',
    "canonical": 'record Broken(int x) { Broken(int y) { this.x = y; } }',
    "break": 'int v = switch(1) {case 1 -> {break;} default -> 0;};',
    "return": 'int v = switch(1) {case 1 -> {return;} default -> 0;};',
    "guard": 'int v = switch(x) {case String s when false -> 1; default -> 0;};',
    "unsafe": 'if (x instanceof java.util.List<String> s) {}',
    "scope": 'if (x instanceof String s) {} System.out.println(s);',
    "or": 'if (x instanceof String s || s.isEmpty()) {}',
    "dominance": 'int v = switch(x) {case Object o -> 0; case String s -> 1;};',
    "missing-default": 'int v = switch(x) {case String s -> 1;};',
    "missing-yield": 'int v = switch(1) {case 1 -> {} default -> 0;};',
    "unassigned": 'int n; int v = switch(1) {case 1 -> n; default -> 0;};',
    "duplicate": 'int v = switch(1) {case 1 -> 2; case 1 -> 3; default -> 0;};',
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler", type=Path)
    parser.add_argument("javac", type=Path)
    args = parser.parse_args()
    javac = args.javac.resolve()
    env = dict(os.environ, JAVA_HOME=str(javac.parent.parent))
    failures = []
    cases = dict(CASES)
    for name, body in REJECT.items():
        cases[name] = body if body.startswith("record ") else "class Test { void f(Object x) {" + body + "} }"
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        source = root / "Test.java"
        for name, code in cases.items():
            source.write_text(code, encoding="utf-8")
            results = []
            valid = True
            for tool, flag in [(javac, "-d"), (args.compiler.resolve(), "-o")]:
                output = root / (name + flag)
                options = [] if tool == javac else ["--compile", "--no-extensions"]
                build = subprocess.run([tool, *options, "--release", "21", flag, output, source],
                                       env=env, capture_output=True, timeout=30)
                if name in REJECT:
                    message = build.stdout + build.stderr
                    ok = build.returncode != 0 and bool(message) and not any(
                        text in message.lower() for text in (b"unordered_map", b"internal compiler",
                                                            b"symbolic ast", b"missing ast binding"))
                    valid &= ok
                    results.append(b"rejected" if ok else message)
                elif build.returncode:
                    valid = False
                    results.append(build.stdout + build.stderr)
                else:
                    run = subprocess.run([javac.with_stem("java"), "-Xverify:all", "-cp", output, "Test"],
                                         env=env, capture_output=True, timeout=30)
                    valid &= run.returncode == 0
                    results.append(run.stdout if not run.returncode else run.stderr)
            if not valid or results[0] != results[1]:
                failures.append(name)
                print(name, "reference", results[0], "actual", results[1])
            else:
                print("PASS", name)
    if failures:
        raise SystemExit("Failed " + ", ".join(failures))


if __name__ == "__main__":
    main()
