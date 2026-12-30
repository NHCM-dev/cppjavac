"""Exercise the warning registry, diagnostics and -W policies using a JDK 21+."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile


ANSI = re.compile(r"\x1b\[[0-9;]*m")
TAG = re.compile(r"\[-W([a-z0-9-]+)]")


def run(*args, env):
    process = subprocess.run(list(map(str, args)), capture_output=True, env=env, timeout=45)
    output = (process.stdout + process.stderr).decode("utf-8", "replace")
    return process.returncode, ANSI.sub("", output)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler", type=Path)
    parser.add_argument("javac", type=Path)
    args = parser.parse_args()
    compiler, javac = args.compiler.resolve(), args.javac.resolve()
    env = dict(os.environ, JAVA_HOME=str(javac.parent.parent))
    code, listing = run(compiler, "--list-warnings", env=env)
    names = re.findall(r"^\((?:ON|all|extra)\)\s+-W([a-z0-9-]+)", listing, re.M)
    assert not code and len(names) == len(set(names)) and "unchecked" in names, listing
    seen = set()
    errors = []
    count = 0

    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)

        def check(label, source, expected="", flags=("-Weverything",), *, fail=False, exact=False,
                  level=("--release", "21"), message=None, output=True):
            nonlocal count
            count += 1
            folder = root / str(count)
            folder.mkdir()
            files = []
            for name, text in (source if isinstance(source, dict) else {"Test.java": source}).items():
                file = folder / name
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text(text, encoding="utf-8")
                files.append(file)
            dest = folder / "out"
            status, log = run(compiler, *level, *flags, "-o", dest, *files, env=env)
            actual = TAG.findall(log)
            wanted = expected.split()
            seen.update(actual)
            good = (status != 0) == fail and set(wanted) <= set(actual)
            good &= not exact or sorted(actual) == sorted(wanted)
            good &= message is None or message in log
            good &= bool(list(dest.rglob("*.class"))) == (output and not fail)
            if not good:
                errors.append(label)
                print("FAIL", label, "expected", wanted, "got", actual, "status", status, log[:2500])
            else:
                print("PASS", label)
            return log

        simple = "class Test {int f(){return 2/0;}}"
        raw = "class Test {java.util.List raw;}"
        check("default-on", simple, "divzero", (), exact=True, message="Test.java:1:")
        check("default-off", raw, flags=(), exact=True)
        check("no-warning", simple, flags=("-Wall", "-w", "-Werror"), exact=True)
        check("last-enable", simple, "divzero", ("-Wnone", "-Wdivzero"), exact=True)
        check("last-disable", simple, flags=("-Wall", "-Wno-divzero"), exact=True)
        check("error", simple, "divzero", ("-Werror",), fail=True, message="error:")
        check("error-enables", raw, "rawtypes", ("-Werror=rawtypes",), fail=True)
        check("exception", simple, "divzero", ("-Wno-error=divzero", "-Werror"), message="warning:")
        check("exception-does-not-enable", raw, flags=("-Werror", "-Wno-error=rawtypes"), exact=True)
        check("severity-reset", simple, "divzero", ("-Werror", "-Wno-error"))
        check("group", raw, "rawtypes", ("-Werror=all", "-Wno-error=rawtypes"))
        check("extra", "class Test{ void f(int a){int j=1;} }", "unused-parameter unused-variable",
              ("-Wextra",), exact=True)
        check("group-off", "class Test{ void f(int a){int j=1;} }", flags=("-Weverything", "-Wno-unused"), exact=True)
        check("inspect", simple, "divzero", ("--inspect", "-Werror"), fail=True)
        check("no-output", simple, "divzero", ("--no-output", "-Wdivzero"), output=False)
        check("errors-unaffected", "class Test { Missing x; }", flags=("-w",), fail=True, message="error:")
        for option in ("--nowarn", "-Wunknown", "-Wno-bogus", "-Werror=", "-Wno-error=typo"):
            check(option, simple, flags=(option,), fail=True, message=option)
        argfile = root / "args.txt"
        argfile.write_text("-Wno-everything -Werror=divzero", encoding="utf-8")
        check("argfile", simple, "divzero", ("@" + str(argfile),), fail=True)

        check("unchecked", """import java.util.*;
class Test {
    void f(Object obj) {
        List raw = new ArrayList();
        raw.add("x");
        List<String> list = raw;
        List<Integer> values = (List<Integer>) obj;
    }
}""", "rawtypes rawtypes unchecked unchecked unchecked", ("-Wall",), exact=True)
        check("unchecked-wildcards-and-fields", """import java.util.List;
class Test {
    static class Box<T> { T value; }
    List<String> f(List<?> values, Box raw) {
        raw.value = "x";
        return (List<String>)values;
    }
}""", "unchecked unchecked", ("-Wunchecked",), exact=True)
        check("generic-clean", """import java.util.*;
class Test {
    void f(List<String> a, Object obj) {
        List<String> s = new ArrayList<>();
        List<?> b = (List<?>) obj;
        s.addAll(a);
        double x = 1.0 / 0;
    }
}""", flags=("-Wall", "-Werror"), exact=True)
        check("suppression", """class Test {
    @SuppressWarnings({"unchecked", "rawtypes"}) void f(Object obj) {
        java.util.List raw = (java.util.List<String>)obj;
    }
    @SuppressWarnings("all") class Inner { int n = 1/0; }
    void g(){ @SuppressWarnings("rawtypes") java.util.List raw; }
    int value = 1/0;
}""", "divzero", ("-Wall",), exact=True)
        check("unknown-suppression", 'class Test {@SuppressWarnings("typo") void f(){}}', "unknown-suppression")
        check("api", {"Old.java": """class Old {
    @Deprecated static void old(){}
    @Deprecated(forRemoval=true) static int x;
}
class Helper {}
""", "Test.java": """class Test {
    Helper h;
    void f(){ Old.old(); System.out.println(Old.x); new java.util.Date().getYear(); }
}"""}, "auxiliaryclass deprecation removal deprecation", ("-Wall",), exact=True)
        check("doc-comments", """class Test {
    /** first */ /** @deprecated use replacement */ void old() {}
}""", "dangling-doc-comments dep-ann")
        check("documented-api", """class Old {
    /** @deprecated replace this */ public static void m(){}
}
class Test {void call(){Old.m();}}""", "deprecation", ("-Wdeprecation",), exact=True)
        check("declarations", """strictfp class Test implements java.io.Serializable {
    private int x;
    private void unused(int x) {}
    public Test(){ call(); }
    void call(){}
    public boolean equals(Object o) {return this == o;}
    interface A {void a(String s);}
    interface B {void b(Integer n);}
    void invoke(A a) {}
    void invoke(B b) {}
}""", "serial strictfp overrides missing-override unused-field unused-method shadow this-escape overloads")
        check("serial-clean", """class Test implements java.io.Serializable {
    private static final long serialVersionUID = 1L;
}""", flags=("-Wall", "-Werror"), exact=True)
        check("control", """enum E {A,B}
class Test {
    void f(int x, boolean ok, E e) {
        if (true);
        if (ok = true) {}
        while (ok);
        switch(x) {case 1: x++; case 2: break;}
        switch(e) {case A: break; default: break;}
        boolean v = ok == true;
        int n = ok ? (x == 0 ? 1 : 2) : 0;
        ;
        try(java.io.StringReader r = new java.io.StringReader("test")){}
        try {} catch (Exception ex) {} finally { return; }
    }
}""", """constant-condition empty empty-block assignment-condition empty-loop switch-default
fallthrough switch-enum boolean-comparison nested-conditional redundant-semicolon try broad-catch empty-catch finally""")
        check("values", """import java.util.Set;
import java.lang.String;
class Test {
    static int count;
    void f(Test t, String s, int x, double d) {
        int a = (int)x;
        int b = x << 40;
        double n = x/2;
        t.count++;
        x += 0.5;
        x = x;
        if (x == x || d == 0.1 || s == "hi") {}
        s.equals(null);
        s.trim();
        ((String)null).length();
        new Thread().run();
        int[] array = new int[-2];
        array.equals(s);
        array.toString();
        Integer lock = 1;
        synchronized(lock){}
    }
}""", """unused-import redundant-import cast shift-count integer-division static lossy-conversions self-assign
self-comparison float-equality string-comparison equals-null ignored-result null-dereference thread-run
negative-array-size array-equals array-to-string identity""")
        check("varargs", """class Test {
    static <T> void f(T... ts){}
    @SafeVarargs static <T> T[] expose(T... ts){ return ts; }
}""", "unchecked varargs")
        check("text-block", 'class Test { String x = """\n abc   \n """; }', "text-blocks")
        check("indentation", 'class Test { String x = """\n  a\n\tb\n  """; }', "text-blocks")
        check("text-block-source-level", 'class Test { String x = """\n a\n """; }',
              level=("--release", "14"), fail=True)
        # Compare the actual constant, including indentation, escaped space and continuation.
        text = 'class Test {public static void main(String[] args) {System.out.print("""\n' \
               '    alpha  \n      beta\\s\n    abc\\\n    xyz\n    """ );}}'
        check("text-block-runtime", text, "text-blocks")
        reference = root / "reference"
        status, log = run(javac, "--release", "21", "-d", reference, root / str(count) / "Test.java", env=env)
        assert not status, log
        java = javac.with_stem("java")
        expected = run(java, "-Xverify:all", "-cp", reference, "Test", env=env)
        actual = run(java, "-Xverify:all", "-cp", root / str(count) / "out", "Test", env=env)
        assert expected[0] == 0 and expected == actual, (expected, actual)
        check("clash", "class Test{} class TEST{}", "output-file-clash", ("-Werror=output-file-clash",), fail=True)
        check("path", "class Test{}", "path", ("-Wall", "-cp", root / "absent.jar"))
        check("options", "class Test{}", "options", level=("--source", "8", "--target", "11"))

        lib = root / "lib"
        src = root / "Lib.java"
        src.write_text("""public class Lib {
    @Deprecated public static void old() {}
    @Deprecated(forRemoval=true) public static int x;
}""", encoding="utf-8")
        status, log = run(javac, "--release", "21", "-d", lib, src, env=env)
        assert not status, log
        client = "class Test { int f(){Lib.old();return Lib.x;} }"
        check("external-api", client, "deprecation removal", ("-Wall", "-cp", lib), exact=True)
        # Change only the class version header, leaving valid field and method metadata intact.
        binary = lib / "Lib.class"
        original = binary.read_bytes()
        for minor, category in ((65535, "preview"), (1, "classfile")):
            binary.write_bytes(original[:4] + minor.to_bytes(2, "big") + original[6:])
            check(category, "class Test { Lib value; }", category, ("-Wall", "-cp", lib))
        binary.write_bytes(original)
        marker = root / "Restricted.java"
        marker.write_text("package jdk.internal.javac; public @interface Restricted {}", encoding="utf-8")
        src.write_text("public class Lib { @jdk.internal.javac.Restricted public static void call() {} }",
                       encoding="utf-8")
        status, log = run(javac, "--release", "8", "-Xlint:-options", "-d", lib, marker, src, env=env)
        assert not status, log
        check("restricted", "class Test { void f(){Lib.call();} }", "restricted", ("-Wall", "-cp", lib))
        service = lib / "META-INF/services/javax.annotation.processing.Processor"
        service.parent.mkdir(parents=True)
        service.write_text("example.Processor\n", encoding="utf-8")
        check("processor", "class Test{}", "processing", ("-Wall", "-cp", lib))
        check("module", {"module-info.java": "module sample2 { exports api; opens missing; }",
                         "api/Test.java": "package api; class Hidden{} public class Test { public Hidden f; }"},
              "module opens exports missing-explicit-ctor")

        # Automatic module names are inferred from the two jar filenames.
        mods = root / "mods"
        mods.mkdir()
        for jar in ("first", "second"):
            with zipfile.ZipFile(mods / (jar + ".jar"), "w") as archive:
                archive.writestr("META-INF/MANIFEST.MF", "Manifest-Version: 1.0\r\n\r\n")
        with zipfile.ZipFile(mods / "jdk.incubator.sample.jar", "w") as archive:
            archive.writestr("META-INF/MANIFEST.MF", "Manifest-Version: 1.0\r\n\r\n")
        check("incubating", {"module-info.java": "module app {requires jdk.incubator.sample;}"},
              "incubating", ("-Wall", "--module-path", mods))
        check("automatic", {"module-info.java": "module app {requires first; requires transitive second;}"},
              "requires-automatic requires-transitive-automatic", ("-Wall", "--module-path", mods))

    print(f"{count - len(errors)}/{count} cases passed, {len(seen)}/{len(names)} warning categories triggered")
    if set(names) != seen:
        errors.append("warning registry mismatch: " + str(sorted(set(names) ^ seen)))
    if errors:
        raise SystemExit(", ".join(errors))


if __name__ == "__main__":
    main()
