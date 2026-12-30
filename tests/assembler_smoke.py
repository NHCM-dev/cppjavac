"""Compare assembler behavior with javac and check bytecode for common redundant operations."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


CASES = {
    "private_static_outer_field": "hidden = n; return Reader.read();",
    "assign_int": "int x = 1; x = n; return x;",
    "assign_long": "long x = 1; x = n; return x;",
    "assign_reference": 'String x = ""; x = "ok"; return x;',
    "assign_chain": "int x, y; x = y = n; return x * y;",
    "assign_value": "int x; return (x = n) + x;",
    "discard_int_increment": "int x = n; x++; return x;",
    "discard_int_decrement": "int x = n; --x; return x;",
    "discard_int_add": "int x = n; x += 127; return x;",
    "discard_int_subtract": "int x = n; x -= 128; return x;",
    "discard_int_large_add": "int x = n; x += 128; return x;",
    "discard_long_increment": "long x = n; x++; return x;",
    "discard_long_prefix": "long x = n; ++x; return x;",
    "discard_long_decrement": "long x = n; x--; return x;",
    "discard_double_increment": "double x = n; x++; return x;",
    "postfix_value": "long x = n; return x++ * 10 + x;",
    "prefix_value": "long x = n; return ++x * 10 + x;",
    "nested_update": "long x = n; x += (x = 7); return x;",
    "compound_value": "int x = n; return (x += 3) * x;",
    "byte_narrowing": "byte x = 127; x++; return x;",
    "short_narrowing": "short x = 32767; x += n; return x;",
    "char_narrowing": "char x = 0; --x; return (int) x;",
    "boxed_increment": "Integer x = n; x++; return x;",
    "boxed_postfix": "Long x = (long) n; Long old = x++; return old * 10 + x;",
    "double_compound": "double x = n; x /= 2; return x;",
    "mixed_compound": "int x = n; x *= 1.5; return x;",
    "compound_remainder": "int x = 19; x %= n + 1; return x;",
    "compound_unsigned_shift": "int x = -1; x >>>= n; return x;",
    "compound_signed_shift": "long x = -16; x >>= n; return x;",
    "compound_left_shift": "long x = 1; x <<= n + 32; return x;",
    "compound_bitwise": "int x = 42; x ^= n; x &= 31; x |= 64; return x;",
    "compound_boolean": "boolean x = n > 0; x &= n < 2; x ^= n == 3; return x;",
    "compound_string": 'String s = "v"; s += n; return s;',
    "field_write": "Box b = new Box(); b.value = n; return b.value;",
    "field_update": "Box b = new Box(); b.value += n; return b.value;",
    "field_postfix": "Box b = new Box(); return b.value++ * 10 + b.value;",
    "static_field_write": "counter = n; return counter;",
    "static_field_update": "counter = 10; counter ^= n; return counter;",
    "array_write": "long[] a = {1, 2}; a[n & 1] = n; return a[0] + a[1];",
    "array_update": "long[] a = {1, 2}; a[n & 1] += n; return a[0] + a[1];",
    "array_postfix": "int[] a = {n}; return a[0]++ * 10 + a[0];",
    "array_index_once": "counter = 0; int[] a = {n}; a[counter++]++; return counter * 10 + a[0];",
    "array_receiver_once": "counter = 0; int[] a = {n}; touch(a)[0] += n; return 100 * counter + a[0];",
    "array_evaluation_order": "int[] a = {1, 2}; int i = 0; a[i++] += a[i]; return a[0] * 10 + i;",
    "reference_array_write": 'Object[] a = new String[1]; a[0] = "x"; return a[0];',
    "multidimensional_array": "int[][] a = {{n}, {n + 1, n + 2}}; return a[0][0] + a[1].length;",
    "if_else": "if (n < 2) return n + 1; else return n - 1;",
    "nested_if": "if (n > 0) { if ((n & 1) != 0) return 10; } return 20;",
    "else_if": "if (n == 0) return 0; else if (n == 2) return 2; else return -1;",
    "conditional_int": "return n > 1 ? n : -n;",
    "conditional_widening": "return n > 1 ? 10000000000L : n;",
    "conditional_reference": 'return n > 1 ? "yes" : new StringBuilder("no").toString();',
    "and_short_circuit": "counter = 0; boolean x = n != 0 && ++counter == 1; return x ? counter : -1;",
    "or_short_circuit": "counter = 0; boolean x = n == 0 || ++counter == 1; return x ? counter : -1;",
    "boolean_negation": "return !(n < 1 || n > 3);",
    "boolean_eager": "counter = 0; boolean x = (n == 0) | (++counter == 1); return x && counter == 1;",
    "for_count": "int sum = 0; for (int i = 0; i < n; i++) sum += i; return sum;",
    "for_multi_update": "int sum = 0; for (int i = 0, j = n; i < j; i++, j--) sum += j - i; return sum;",
    "for_expression_init": "int i; for (i = n; i > 0; --i) {} return i;",
    "for_forever_break": "int x = n; for (;;) { if (x == 0) break; x--; } return x;",
    "while_count": "int x = n; while (x > 0) x--; return x;",
    "while_continue": "int x = 0, sum = 0; while (x < n) { if ((++x & 1) == 0) continue; sum += x; } return sum;",
    "do_while": "int x = n; do { x--; } while (x > 0); return x;",
    "do_continue": "int x = 0; do { x++; if (x <= n) continue; break; } while (x < n + 1); return x;",
    "enhanced_for_array": "int sum = 0; for (int x : new int[]{n, 2, 3}) sum += x; return sum;",
    "enhanced_for_iterable": "int sum = 0; for (Integer x : java.util.Arrays.asList(n, 2, 3)) sum += x; return sum;",
    "labeled_break": "int x = 0; outer: for (int i=0; i<4; ++i) { for (int j=0; j<4; ++j) { if (i+j>n) break outer; x++; } } return x;",
    "labeled_continue": "int x = 0; outer: for (int i=0; i<3; ++i) { for (int j=0; j<3; ++j) { if (j==n) continue outer; x++; } } return x;",
    "labeled_block": "int x = n; block: { if (x == 0) break block; x += 2; } return x;",
    "switch_fallthrough": "int x = 0; switch (n) { case 0: x++; case 1: x += 2; break; default: x = 9; } return x;",
    "switch_sparse": "switch (n * 100) { case 0: return 1; case 100: return 2; case 300: return 3; default: return 4; }",
    "switch_string": 'switch ("v" + n) { case "v0": return 0; case "v2": return 2; default: return -1; }',
    "switch_enum": "switch (n > 1 ? Kind.A : Kind.B) { case A: return 5; case B: return 7; default: return 0; }",
    "switch_in_loop": "int x = 0; for (int i = 0; i < 4; i++) { switch (i) { case 0: continue; case 1: x += n; break; default: x++; } } return x;",
    "switch_scoped_case": "switch (n) { case 0: { int x = n + 2; return x * 2; } default: return n; }",
    "try_catch": 'try { if (n == 0) throw new IllegalStateException("bad"); return n; } catch (IllegalStateException e) { return e.getMessage().length(); }',
    "multi_catch": "try { if (n == 0) throw new IllegalArgumentException(); if (n == 1) throw new IllegalStateException(); return n; } catch (IllegalArgumentException | IllegalStateException e) { return -1; }",
    "finally_return": "counter = 0; try { return n + 1; } finally { counter++; if (n == 2) return counter; }",
    "finally_break": "int x = 0; while (x < 5) { try { if (x == n) break; } finally { x++; } } return x;",
    "finally_continue": "int x = 0; for (int i = 0; i < 4; i++) { try { if (i == n) continue; x += 2; } finally { x++; } } return x;",
    "resource_close": "counter = 0; try (Resource a = new Resource(1); Resource b = new Resource(n)) { counter = 4; } return counter;",
    "resource_suppressed": 'try (Resource r = new Resource(-1)) { throw new IllegalArgumentException("body"); } catch (RuntimeException e) { return e.getMessage() + e.getSuppressed().length; }',
    "synchronized_block": "Object lock = new Object(); synchronized (lock) { return n + 2; }",
    "synchronized_exception": "Object lock = new Object(); try { synchronized (lock) { throw new IllegalStateException(); } } catch (IllegalStateException e) { return Thread.holdsLock(lock); }",
    "assert_enabled": "try { assert n > 0 : n; } catch (AssertionError e) { return 1; } return 0;",
    "lambda_capture": "java.util.function.IntUnaryOperator f = x -> x + n; return f.applyAsInt(5);",
    "lambda_block": "java.util.function.IntUnaryOperator f = x -> { int y = 2 * x; return y - n; }; return f.applyAsInt(5);",
    "static_method_reference": "java.util.function.IntUnaryOperator f = Math::abs; return f.applyAsInt(-n);",
    "bound_method_reference": 'String s = "abcd"; java.util.function.IntSupplier f = s::length; return f.getAsInt() + n;',
    "unbound_method_reference": 'java.util.function.ToIntFunction<String> f = String::length; return f.applyAsInt("v" + n);',
    "constructor_reference": "java.util.function.Supplier<Box> f = Box::new; return f.get().value + n;",
    "array_constructor_reference": "java.util.function.IntFunction<int[]> f = int[]::new; return f.apply(n).length;",
    "anonymous_capture": "return new java.util.function.IntSupplier() { public int getAsInt() { return n + 1; } }.getAsInt();",
    "local_class_capture": "class Local { int get() { return n + 2; } } return new Local().get();",
    "generic_return_cast": "java.util.List<String> a = java.util.Arrays.asList(\"value\"); return a.get(0).length() + n;",
    "generic_varargs": "return java.util.Arrays.asList(n, n + 1, n + 2).get(1);",
    "instanceof_cast": 'Object o = n > 0 ? "x" : Integer.valueOf(n); return o instanceof String ? ((String)o).length() : 0;',
    "interface_cast": 'Object o = n > 0 ? new StringBuilder("abc") : null; return o instanceof CharSequence && ((CharSequence) o).length() > n;',
    "primitive_cast": "return (int) (n * 2.75);",
    "primitive_widening": "return (double) (long) n + 0.5;",
    "string_concat": 'return "n=" + n + ", ok=" + (n > 0);',
    "char_array_concat": 'return ("value=" + new char[]{\'a\'}).startsWith("value=[C@");',
    "array_clone": "long[] a = {n}; long[] b = a.clone(); b[0]++; return a[0] * 10 + b[0];",
    "varargs_primitive": "return sum(n, n + 1, n + 2);",
    "overloaded_call": 'return overload(n) + overload("v");',
    "constructor_delegation": "Pair p = new Pair(n); return p.left * p.right;",
    "char_array_constructor": "return new String(new char[]{'a', (char) ('0' + n)});",
    "conditional_boxing": 'Object x = n == 0 ? "zero" : Integer.valueOf(n); return x.toString();',
    "nested_finally": "counter = 0; try { try { return n; } finally { counter += 1; } } finally { if (n == 0) return counter + 2; }",
}


# These statement forms have a direct load/compute/store lowering. An exact sequence
# also catches hidden temporaries, duplicate results, and pops.
OPCODES = {
    "assign_int": "iconst_1 istore_1 iload_0 istore_1 iload_1 ireturn",
    "assign_long": "lconst_1 lstore_1 iload_0 i2l lstore_1 lload_1 lreturn",
    "assign_reference": "ldc astore_1 ldc astore_1 aload_1 areturn",
    "discard_int_increment": "iload_0 istore_1 iinc iload_1 ireturn",
    "discard_int_decrement": "iload_0 istore_1 iinc iload_1 ireturn",
    "discard_int_add": "iload_0 istore_1 iinc iload_1 ireturn",
    "discard_int_subtract": "iload_0 istore_1 iinc iload_1 ireturn",
    "discard_int_large_add": "iload_0 istore_1 iload_1 sipush iadd istore_1 iload_1 ireturn",
    "discard_long_increment": "iload_0 i2l lstore_1 lload_1 lconst_1 ladd lstore_1 lload_1 lreturn",
    "discard_long_prefix": "iload_0 i2l lstore_1 lload_1 lconst_1 ladd lstore_1 lload_1 lreturn",
    "discard_long_decrement": "iload_0 i2l lstore_1 lload_1 lconst_1 lsub lstore_1 lload_1 lreturn",
    "discard_double_increment": "iload_0 i2d dstore_1 dload_1 dconst_1 dadd dstore_1 dload_1 dreturn",
}


def source_text():
    returns = {
        "assign_int": "int", "assign_long": "long", "assign_reference": "String",
        "discard_int_increment": "int", "discard_long_increment": "long",
        "discard_int_decrement": "int", "discard_int_add": "int",
        "discard_int_subtract": "int", "discard_int_large_add": "int",
        "discard_long_prefix": "long", "discard_long_decrement": "long",
        "discard_double_increment": "double",
    }
    methods = "\n".join(
        f"    static {returns.get(name, 'Object')} {name}(int n) {{ {body} }}"
        for name, body in CASES.items()
    )
    calls = "\n".join(f'            System.out.println("{name}=" + {name}(n));' for name in CASES)
    return f"""class AssemblerCases {{
    static int counter;
    private static long hidden;
    static class Reader {{ static long read() {{ return hidden; }} }}
    static class Box {{ long value = 1; }}
    enum Kind {{ A, B }}
    static class Pair {{
        int left, right;
        Pair(int n) {{ this(n, n + 1); }}
        Pair(int left, int right) {{ this.left = left; this.right = right; }}
    }}
    static class Resource implements AutoCloseable {{
        int id;
        Resource(int id) {{ this.id = id; }}
        public void close() {{
            if (id < 0) throw new IllegalStateException("close");
            counter = counter * 10 + id;
        }}
    }}
    static int[] touch(int[] array) {{ counter++; return array; }}
    static int sum(int... values) {{ int sum = 0; for (int value : values) sum += value; return sum; }}
    static String overload(int value) {{ return "i" + value; }}
    static String overload(String value) {{ return "s" + value; }}
    static void debugWideLocal() {{ int first = 1; long finalWideLocal = 2L; }}
    static void debugGenericLocal() {{ java.util.List<String> finalGenericLocal = null; }}
{methods}
    public static void main(String[] args) {{
        for (int n = 0; n < 4; n++) {{
{calls}
        }}
    }}
}}
"""


def run(*args, env=None):
    result = subprocess.run(args, env=env, capture_output=True, encoding="utf-8", errors="replace", timeout=60)
    if result.returncode:
        raise RuntimeError(f"{args[0]} exited with {result.returncode}\n{result.stdout}{result.stderr}")
    return result.stdout


def method_opcodes(disassembly, name, parameters="int"):
    lines = disassembly.splitlines()
    start = next(i for i, line in enumerate(lines) if re.search(rf"\b{name}\({re.escape(parameters)}\);$", line))
    instructions = []
    for line in lines[start + 1:]:
        if not line.strip():
            break
        if match := re.match(r"\s*\d+:\s+(\w+)", line):
            instructions.append(match[1])
    return " ".join(instructions)


def check_nested_access_and_method_handles(compiler, javac, env, root):
    base = root / "Parent.java"
    base.write_text("""package api;
        public class Parent {
            protected int value = 12;
            protected Parent(int n) { value = n; }
        }
    """, encoding="utf-8")
    source = root / "HandleTest.java"
    source.write_text("""import java.lang.invoke.*;
        public class HandleTest extends api.Parent {
            HandleTest() { super(7); }
            class Nested extends api.Parent {
                Nested() { super(HandleTest.this.value); }
                int read() { return HandleTest.this.value + value; }
            }
            static String label;
            @SuppressWarnings("unchecked")
            static <T> T unchecked(Class<T> type, Object o) { return (T)o; }
            static void setLabel(Class<?> c) { label = c.getName(); }
            static long twice(long x) { return x * 2; }
            public static void main(String[] args) throws Throwable {
                MethodHandles.Lookup lookup = MethodHandles.lookup();
                MethodHandle h = lookup.findStatic(HandleTest.class, "setLabel",
                    MethodType.methodType(void.class, Class.class));
                h.invokeExact((Class<?>) String.class);
                System.out.println(label);
                h = lookup.findStatic(HandleTest.class, "twice", MethodType.methodType(long.class, long.class));
                System.out.println((long) h.invokeExact(21L));
                HandleTest outer = new HandleTest();
                System.out.println(outer.new Nested().read());
                Object value = unchecked(String.class, Integer.valueOf(10));
                System.out.println(value);
            }
        }
    """, encoding="utf-8")
    actual, reference = root / "handle-actual", root / "handle-reference"
    run(compiler, "--compile", "--source", "8", "-o", actual, base, source, env=env)
    run(javac, "-Xlint:-options", "--release", "8", "-d", reference, base, source)
    java = javac.with_stem("java")
    result = run(java, "-Xverify:all", "-cp", actual, "HandleTest")
    expected = run(java, "-Xverify:all", "-cp", reference, "HandleTest")
    if result != expected:
        raise AssertionError(f"Expected {expected!r}, got {result!r}")


def check_optimizations(compiler, javac, env, root):
    source = root / "OptimizationCases.java"
    source.write_text("""class ExternalConstant {
        static { System.out.println("unexpected class initialization"); }
        static final int VALUE = 17;
    }
    public class OptimizationCases {
        static final int VALUE = 2 + 3;
        static int visits;
        static int arithmetic() { return (3 + 4) * 5; }
        static int local() { final int value = 7; return value; }
        static int field() { return VALUE; }
        static int branch() { if (false) return 9; else return 2; }
        static int localUpdate(int value) { value++; return value; }
        static int definite() {
            int value;
            if (4 > 3) value = 11;
            return value;
        }
        static int loop() { while (1 < 2) { if (visits == 0) return 21; } }
        static ExternalConstant qualifier() { visits++; return null; }
        static int external() { return qualifier().VALUE; }
        static boolean stringIdentity() { return ("a" + "b") == "ab"; }
        static String concat(String value) { return value + "a" + "b"; }
        static int defaultValue(int n = 3 + 4) { return n; }
        static int useDefault() { return defaultValue(); }
        static int applyLambda() {
            return ((java.util.function.IntSupplier) () -> 6).getAsInt();
        }
        public static void main(String[] args) {
            new Object();
            System.out.println(arithmetic() + local() + field() + branch() + localUpdate(1));
            System.out.println(definite() + loop() + external() + visits);
            System.out.println(stringIdentity() + concat("x"));
            System.out.println(useDefault() + applyLambda());
        }
    }""", encoding="utf-8")
    expected = ["51", "50", "truexab", "13"]
    java, javap = javac.with_stem("java"), javac.with_stem("javap")
    dumps = {}
    for name, flags in (
        ("default", []),
        ("no-opt", ["--no-optimization"]),
        ("no-opts", ["--no-optimizations"]),
        ("fold-only", ["--no-optimization", "-opt:constant-folding"]),
        ("all", ["--no-optimization", "-opt:all"]),
    ):
        output = root / name
        run(compiler, "--compile", *flags, "-o", output, source, env=env)
        result = run(java, "-Xverify:all", "-cp", output, "OptimizationCases").splitlines()
        if result != expected:
            raise AssertionError(f"{name}: expected {expected!r}, got {result!r}")
        dumps[name] = run(javap, "-c", "-p", output / "OptimizationCases.class")

    if dumps["default"] != dumps["all"] or dumps["no-opt"] != dumps["no-opts"]:
        raise AssertionError("Optimization CLI aliases generated different bytecode")
    for method, parameters, opcode in (
        ("arithmetic", "", "imul"), ("local", "", "iload_0"), ("field", "", "getstatic"),
        ("branch", "", "ifeq"), ("localUpdate", "int", "iadd"), ("applyLambda", "", "invokeinterface"),
    ):
        disabled = method_opcodes(dumps["no-opt"], method, parameters).split()
        enabled = method_opcodes(dumps["default"], method, parameters).split()
        if opcode not in disabled or opcode in enabled:
            raise AssertionError(f"{method}: expected {opcode} only without optimization, got {disabled} and {enabled}")
    if "imul" in method_opcodes(dumps["fold-only"], "arithmetic", ""):
        raise AssertionError("Explicitly enabling constant folding did not remove multiplication")
    if "getstatic" not in method_opcodes(dumps["fold-only"], "field", ""):
        raise AssertionError("Constant folding also enabled constant field inlining")
    if "getstatic" in method_opcodes(dumps["no-opt"], "external", ""):
        raise AssertionError("Reading a constant initialized its declaring class")
    if "cppjavac-default-" not in dumps["no-opt"] or "cppjavac-default-" in dumps["default"]:
        raise AssertionError("Default arguments did not switch between forwarding and inlining")
    if "intern" not in dumps["no-opt"] or "intern" in dumps["default"]:
        raise AssertionError("Constant string identity was lost when disabling constant folding")
    for name, allocations in (("default", 1), ("no-opt", 2)):
        opcodes = method_opcodes(dumps[name], "concat", "java.lang.String").split()
        if opcodes.count("new") != allocations:
            raise AssertionError(f"{name}: expected {allocations} StringBuilder allocation(s), got {opcodes}")


def check_implicit_arrays(compiler, javac, env, root):
    source = root / "ImplicitArrays.java"
    source.write_text("""public class ImplicitArrays {
        static int[] initial = {1, 2};
        static int count;
        static int[] flat() { return {3, 4}; }
        static Object[] mixed() { return {"keep", new int[][]{{5}, null}}; }
        static String choose(Object[] values) { return "Object"; }
        static String choose(String[] values) { return "String"; }
        static <T> T first(T[] values) { return values[0]; }
        static int sum(int... values) { return values[0] + values[1]; }
        public static void main(String[] args) {
            int[] a = flat(), b = flat();
            a[0] = 90;
            Object[] x = mixed(), y = mixed();
            ((int[][]) x[1])[0][0] = 90;
            int[] assigned;
            assigned = {++count, ++count};
            System.out.println(a != b && b[0] == 3 && initial[0] == 1);
            System.out.println(x != y && x[1] != y[1] && ((int[][]) y[1])[0][0] == 5
                && ((int[][]) y[1])[1] == null && y[0].equals("keep"));
            System.out.println(sum({assigned[0], assigned[1]}) + ":" + choose({"x"}) + ":" + first({"y"}));
        }
    }""", encoding="utf-8")
    output = root / "arrays"
    run(compiler, "--compile", "-ext:implicit-new-array", "-o", output, source, env=env)
    actual = run(javac.with_stem("java"), "-Xverify:all", "-cp", output, "ImplicitArrays")
    if actual.splitlines() != ["true", "true", "3:String:y"]:
        raise AssertionError(f"Unexpected implicit-array results: {actual!r}")
    dump = run(javac.with_stem("javap"), "-c", "-p", output / "ImplicitArrays.class")
    if "newarray" not in method_opcodes(dump, "flat", "") or ".clone:()Ljava/lang/Object;" in dump:
        raise AssertionError("Expected direct array allocation without a clone call")

    for code, flags, expected in (
        ("int[] a; a = {1, 2};", [], "Expected an expression"),
        ("int a; a = {1, 2};", ["-ext:implicit-new-array"], "array initializer cannot initialize"),
        ('int[] a; a = {"x"};', ["-ext:implicit-new-array"], "cannot be converted"),
    ):
        source.write_text(f"class ImplicitArrays {{ void test() {{ {code} }} }}", encoding="utf-8")
        rejected = subprocess.run([compiler, "--compile", "--no-extensions", *flags, "--no-output", source], env=env,
                                  capture_output=True, encoding="utf-8", errors="replace", timeout=60)
        if not rejected.returncode or expected not in rejected.stderr:
            raise AssertionError(f"Expected {expected!r} for {code!r}: {rejected.stderr}")


def check_implicit_collections(compiler, javac, env, root):
    source = root / "ImplicitCollections.java"
    source.write_text("""import java.util.*;
    public class ImplicitCollections {
        static int count;
        static int next() { return ++count; }
        static final class Bag extends ArrayList<String> {}
        static <T> T first(List<T> values) { return values.get(0); }
        static Map<String, Integer> map() { return {{"b", next()}, {"a", next()}, {"b", next()}}; }
        public static void main(String[] args) {
            List<String> list = {"first", null};
            list = {"second", list.get(1)};
            Set<Integer> set = {3, 1, 3};
            Map<String, Integer> map = map();
            List<List<Integer>> nested = {{1, 2}, {}};
            LinkedList<String> concrete = {"concrete"};
            Bag bag = {args.length == 0 ? "bag" : "other"};
            System.out.println((list instanceof ArrayList) + ":" + list);
            System.out.println((set instanceof LinkedHashSet) + ":" + set);
            System.out.println((map instanceof LinkedHashMap) + ":" + map);
            System.out.println(nested + ":" + concrete + ":" + first({"argument"}));
            System.out.println(bag);
        }
    }""", encoding="utf-8")
    output = root / "collections"
    flags = ["--compile", "--no-extensions", "-ext:implicit-new-collection"]
    run(compiler, *flags, "-o", output, source, env=env)
    actual = run(javac.with_stem("java"), "-Xverify:all", "-cp", output, "ImplicitCollections")
    expected = ["true:[second, null]", "true:[3, 1]", "true:{b=3, a=2}",
                "[[1, 2], []]:[concrete]:argument", "[bag]"]
    if actual.splitlines() != expected:
        raise AssertionError(f"Unexpected implicit collection results: {actual!r}")
    dump = run(javac.with_stem("javap"), "-c", "-p", output / "ImplicitCollections.class")
    for owner, capacity in (("ArrayList", 2), ("LinkedHashSet", 4), ("LinkedHashMap", 4)):
        constructor = rf'iconst_{capacity}\s+\d+:\s+invokespecial[^\n]+java/util/{owner}\."<init>":\(I\)V'
        if not re.search(constructor, dump):
            raise AssertionError(f"Expected a capacity of {capacity} for {owner}")
    if 'java/util/LinkedList."<init>":()V' not in dump:
        raise AssertionError("Expected the no-argument LinkedList constructor")

    for declaration, options, expected_error in (
        ('List<String> value = {"x"};', ["--compile", "--no-extensions"], "cannot initialize"),
        ("List<String> value = {1};", flags, "cannot be converted"),
        ('Map<String, Integer> value = {{"x"}};', flags, "map initializer entries"),
        ("void f() { int[] a; a = {1}; }", flags, "cannot initialize"),
    ):
        source.write_text(f"import java.util.*; class ImplicitCollections {{ {declaration} }}", encoding="utf-8")
        result = subprocess.run([compiler, *options, "--no-output", source], env=env,
                                capture_output=True, encoding="utf-8", errors="replace", timeout=60)
        if not result.returncode or expected_error not in result.stderr:
            raise AssertionError(f"Expected {expected_error!r}: {result.stderr}")


def check_implicit_records(compiler, javac, env, root):
    if int(re.search(r"javac (\d+)", run(javac, "-version"))[1]) < 16:
        return
    library = root / "record-library"
    record = root / "PairRecord.java"
    record.write_text("""public record PairRecord<T>(T label, long value) {
        public PairRecord(long ignored, T label) { this(label, -1L); }
    }""", encoding="utf-8")
    run(javac, "-d", library, record)
    source = root / "ImplicitRecords.java"
    source.write_text("""public class ImplicitRecords {
        static int count;
        static int next() { return ++count; }
        static PairRecord<String> pair() { return {"return", next()}; }
        static PairRecord<String> named(boolean flag) {
            return {.value = flag ? next() : -1L, .label = "named" + next(),};
        }
        static String read(PairRecord<PairRecord<Integer>> record) {
            return record.label().label() + ":" + record.label().value() + ":" + record.value();
        }
        public static void main(String[] args) {
            PairRecord<String> pair = {"first", next()};
            System.out.println(pair.label() + ":" + pair.value());
            pair = {"assigned", next()};
            System.out.println(pair.label() + ":" + pair.value());
            System.out.println(pair().label());
            System.out.println(read({{4, next()}, next()}));
            PairRecord<String> named = named(true);
            System.out.println(named.label() + ":" + named.value());
            System.out.println(read({.value = next(), .label = {.value = next(), .label = 10}}));
        }
    }""", encoding="utf-8")
    classes = root / "record-classes"
    flags = ["--compile", "--no-extensions", "-ext:implicit-new-record", "-cp", library]
    run(compiler, *flags, "-o", classes, source, env=env)
    output = run(javac.with_stem("java"), "-Xverify:all", "-cp", os.pathsep.join(map(str, (classes, library))),
                 "ImplicitRecords")
    if output.splitlines() != ["first:1", "assigned:2", "return", "4:4:5", "named7:6", "10:9:8"]:
        raise AssertionError(f"Unexpected implicit record results: {output!r}")

    for declaration, options, message in (
        ('PairRecord<String> r = {"x"};', flags, "requires 2 component value(s)"),
        ('PairRecord<String> r = {1, 2};', flags, "cannot be converted"),
        ('PairRecord<String> r = {.label = "x", .other = 2};', flags, "unknown record component"),
        ('PairRecord<String> r = {.label = "x", .label = "y"};', flags, "initialized more than once"),
        ('PairRecord<String> r = {.label = "x"};', flags, "missing initializer"),
        ('int[] values = {.label = 1};', flags, "cannot initialize"),
        ('PairRecord<String> r = {"x", 1};', ["--no-extensions", "-cp", library], "cannot initialize"),
    ):
        source.write_text(f"class ImplicitRecords {{ {declaration} }}", encoding="utf-8")
        rejected = subprocess.run([compiler, *options, "--no-output", source], env=env,
                                  capture_output=True, encoding="utf-8", errors="replace", timeout=60)
        if not rejected.returncode or message not in rejected.stderr:
            raise AssertionError(f"Expected {message!r}: {rejected.stderr}")


def check_structure_bindings(compiler, javac, env, root):
    dependency = root / "binding-dependency"
    dependency.mkdir()
    supports_records = int(re.search(r"javac (\d+)", run(javac, "-version"))[1]) >= 16
    if supports_records:
        record = root / "BindingRecord.java"
        record.write_text("public record BindingRecord<T>(T label, long amount) {}", encoding="utf-8")
        run(javac, "-d", dependency, record)

    source = root / "StructureBindings.java"
    program = """import java.util.Map;
    public class StructureBindings {
        static int calls;
        static final class Pair { int first = 7; String second = "field"; }
        static int[] numbers() { calls++; return new int[]{3, 4}; }
        static Map.Entry<String, Integer> entry() { return {"entry", 6}; }
        public static void main(String[] args) {
            auto n = 2;
            java.util.function.IntUnaryOperator plus = (auto x) -> x + n;
            const auto [a, b] = numbers();
            auto [key, value] = entry();
            RECORD_BINDING
            auto [first, second] = new Pair();
            first++;
            System.out.println((a + b + plus.applyAsInt(value)) + ":" + calls);
            System.out.println(key + ":" + label + ":" + amount + ":" + first + ":" + second);
            System.out.println(entry() instanceof java.util.AbstractMap.SimpleEntry);
            Map<String, Integer> map = new java.util.LinkedHashMap<>();
            map.put("loop", 9);
            for (auto [k, v] : map.entrySet()) {
                System.out.println(k + ":" + v);
            }
            for (const auto [i, j] : new int[][]{{10, 20}}) {
                System.out.println(i + j);
            }
            try {
                auto [only] = numbers();
                System.out.println(only);
            } catch (ArrayIndexOutOfBoundsException expected) {
                System.out.println("arity");
            }
        }
    }
    """
    record_binding = ('auto [label, amount] = new BindingRecord<String>("record", 5L);' if supports_records
                      else 'String label = "record"; long amount = 5L;')
    source.write_text(program.replace("RECORD_BINDING", record_binding), encoding="utf-8")
    output = root / "structure-bindings"
    options = ["--compile", "--no-extensions", "-ext:structure-binding,auto-as-var", "-cp", dependency]
    run(compiler, *options, "-o", output, source, env=env)
    value = run(javac.with_stem("java"), "-Xverify:all", "-cp", os.pathsep.join(map(str, (output, dependency))),
                "StructureBindings")
    if value.splitlines() != ["15:1", "entry:record:5:8:field", "true", "loop:9", "30", "arity"]:
        raise AssertionError(f"Unexpected structure binding results: {value!r}")

    for statement, message in (
        ("auto missing = null;", "cannot infer a local variable type"),
        ("auto [a] = new Pair();", "cannot bind 1 components"),
        ("const auto [a, b] = new Pair(); a++;", "final"),
    ):
        source.write_text(program.replace("RECORD_BINDING", f"String label = \"record\"; long amount = 5L; {statement}"),
                          encoding="utf-8")
        rejected = subprocess.run([compiler, *options, "--no-output", source], env=env,
                                  capture_output=True, encoding="utf-8", errors="replace", timeout=60)
        if not rejected.returncode or message not in rejected.stderr:
            raise AssertionError(f"Expected {message!r}: {rejected.stderr}")


def check_variable_shadowing(compiler, javac, env, root):
    source = root / "VariableShadowing.java"
    source.write_text("""public class VariableShadowing {
        static void printValues(int value) {
            {
                System.out.println(value);
                long value = 4L;
                value++;
                System.out.println(value);
                {
                    String value = "inner";
                    System.out.println(value);
                }
                System.out.println(value);
            }
            System.out.println(value);
        }
        public static void main(String[] args) {
            printValues(2);
            int[] item = {7};
            for (int item : item) {
                System.out.println(item);
            }
            System.out.println(item.length);
        }
    }""", encoding="utf-8")
    output = root / "variable-shadowing"
    options = ["--compile", "--no-extensions", "-ext:variable-shadowing"]
    run(compiler, *options, "-o", output, source, env=env)
    value = run(javac.with_stem("java"), "-Xverify:all", "-cp", output, "VariableShadowing")
    if value.splitlines() != ["2", "5", "inner", "5", "2", "7", "1"]:
        raise AssertionError(f"Unexpected variable shadowing results: {value!r}")

    rejected = subprocess.run([compiler, "--compile", "--no-extensions", "--no-output", source], env=env,
                              capture_output=True, encoding="utf-8", errors="replace", timeout=60)
    if not rejected.returncode or "duplicate declaration" not in rejected.stderr:
        raise AssertionError(f"Expected a duplicate declaration with shadowing disabled: {rejected.stderr}")

    source.write_text("class VariableShadowing { void f() { int x = 1; long x = 2L; } }", encoding="utf-8")
    rejected = subprocess.run([compiler, *options, "--no-output", source], env=env,
                              capture_output=True, encoding="utf-8", errors="replace", timeout=60)
    if not rejected.returncode or "duplicate declaration" not in rejected.stderr:
        raise AssertionError(f"Expected a duplicate declaration in the same scope: {rejected.stderr}")


def check_local_functions_and_type_aliases(compiler, javac, env, root):
    source = root / "LocalExtensions.java"
    source.write_text("""using Numbers = java.util.ArrayList<Integer>;
    public class LocalExtensions {
        using Count = int;
        using Values = Count[];
        private Count offset = 3;

        Count total(Values values) {
            Count extra;
            Count sum(Count index) {
                if (index == values.length) return extra + offset;
                return values[index] + sum(index + 1);
            }
            extra = 5;
            Count call(Count index) { return sum(index); }
            return call(0);
        }

        public static void main(String[] args) {
            Numbers list = new Numbers();
            list.add(2);
            list.add(4);
            using Ints = LocalExtensions.Values;
            Ints values = new int[]{list.get(0), list.get(1)};
            Count head(Count... values) { return values[0]; }
            Count head(String text) { return text.length(); }
            System.out.println(new LocalExtensions().total(values));
            System.out.println(head(7, 8) + head("abc"));
        }
    }""", encoding="utf-8")
    output = root / "local-extensions"
    flags = ["--compile", "--no-extensions", "-ext:local-functions,type-aliases"]
    run(compiler, *flags, "-o", output, source, env=env)
    result = run(javac.with_stem("java"), "-Xverify:all", "-cp", output, "LocalExtensions")
    if result.splitlines() != ["14", "10"]:
        raise AssertionError(f"Unexpected local extension results: {result!r}")

    for extension, program, message in (
        ("type-aliases", "using A = B; using B = A; class LocalExtensions {}", "cyclic type alias"),
        ("type-aliases", "class LocalExtensions { using A = int; using A = long; }", "duplicate declaration"),
        ("local-functions", "class LocalExtensions { int f() { int n = 1; int g() { return n; } "
                            "n++; return g(); } }", "effectively final"),
        ("local-functions", "class LocalExtensions { int f() { int n; int g() { return n; } "
                            "return g(); } }", "might not have been initialized"),
        ("local-functions", "class LocalExtensions { int f() { { int g() { return 1; } } return g(); } }",
         "no applicable overload"),
    ):
        source.write_text(program, encoding="utf-8")
        result = subprocess.run([compiler, "--no-extensions", f"-ext:{extension}", "--no-output", source], env=env,
                                capture_output=True, encoding="utf-8", errors="replace", timeout=60)
        if not result.returncode or message not in result.stderr:
            raise AssertionError(f"Expected {message!r}: {result.stderr}")

    for program in (
        "using A = int; class LocalExtensions { A value; }",
        "class LocalExtensions { int f() { int g() { return 1; } return g(); } }",
    ):
        source.write_text(program, encoding="utf-8")
        result = subprocess.run([compiler, "--no-extensions", "--no-output", source], env=env,
                                capture_output=True, encoding="utf-8", errors="replace", timeout=60)
        if not result.returncode:
            raise AssertionError(f"Expected the extension to be disabled: {program}")


def check_jni_headers(compiler, javac, env, root):
    source = root / "NativeCases.java"
    source.write_text("""package jni_test;
    public class NativeCases {
        public static native Class<?> probe(String name, IllegalArgumentException error, int[][] matrix);
        private native int[] read();
        private native int[] read(int[] values);
        String read(String value) { return value; }
        static class Nested {
            protected native <T extends Throwable> T vérify(T value, String... names);
        }
    }
    class NoNative {}
    """, encoding="utf-8")
    actual, reference = root / "jni-actual", root / "jni-reference"
    reference.mkdir()
    run(compiler, "--release", "8", "-h", actual, "-o", root / "jni-classes", source, env=env)
    run(javac, "-Xlint:-options", "--release", "8", "-encoding", "UTF-8",
        "-h", reference, "-d", root / "jni-reference-classes", source)
    expected = {
        "jni_test_NativeCases.h": (
            " * Class: jni_test.NativeCases",
            " * Method: public static native java.lang.Class<?> probe(java.lang.String name, "
            "java.lang.IllegalArgumentException error, int[][] matrix)",
            " * Signature: (Ljava/lang/String;Ljava/lang/IllegalArgumentException;[[I)Ljava/lang/Class;",
            " * Method: private native int[] read()",
            " * Method: private native int[] read(int[] values)",
        ),
        "jni_test_NativeCases_Nested.h": (
            " * Class: jni_test.NativeCases$Nested",
            " * Method: protected native T vérify(T value, java.lang.String... names)",
            " * Signature: (Ljava/lang/Throwable;[Ljava/lang/String;)Ljava/lang/Throwable;",
        ),
    }
    if {path.name for path in actual.glob("*.h")} != set(expected):
        raise AssertionError("Unexpected JNI headers")
    for name, comments in expected.items():
        header = (actual / name).read_text(encoding="utf-8")
        ref_header = (reference / name).read_text(encoding="utf-8")
        prototypes = lambda text: [" ".join(item.split()) for item in re.findall(r"JNIEXPORT\s+[^;]+;", text)]
        if any(comment not in header.splitlines() for comment in comments):
            raise AssertionError(f"Unexpected JNI comments in {name}:\n{header}")
        if prototypes(header) != prototypes(ref_header):
            raise AssertionError(f"JNI prototypes differ from javac in {name}:\n{header}")
    dry_run = root / "jni-no-output"
    run(compiler, "--no-output", "-h", dry_run, source, env=env)
    if dry_run.exists():
        raise AssertionError("--no-output generated JNI headers")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("javac", type=Path, help="JDK with javac --release 8 support")
    options = parser.parse_args()
    compiler, javac = options.compiler.resolve(), options.javac.resolve()
    env = {**os.environ, "JAVA_HOME": str(javac.parent.parent)}
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        source = root / "AssemblerCases.java"
        source.write_text(source_text(), encoding="utf-8")
        actual, reference = root / "actual", root / "reference"
        reference.mkdir()
        run(compiler, "--compile", "--source", "8", "-o", actual, source, env=env)
        run(javac, "-Xlint:-options", "-g", "--release", "8", "-d", reference, source)
        java = javac.with_stem("java")
        result = run(java, "-ea", "-Xverify:all", "-cp", actual, "AssemblerCases").splitlines()
        expected = run(java, "-ea", "-Xverify:all", "-cp", reference, "AssemblerCases").splitlines()
        if len(result) != len(expected):
            raise AssertionError(f"Expected {len(expected)} results, got {len(result)}")
        for line, (want, got) in enumerate(zip(expected, result), 1):
            if want != got:
                raise AssertionError(f"Result {line}: expected {want!r}, got {got!r}")
        dump = run(javac.with_stem("javap"), "-c", "-p", actual / "AssemblerCases.class")
        if ("java/lang/StringBuilder.append:(I)Ljava/lang/StringBuilder;" not in dump
                or "java/lang/StringBuilder.append:(Ljava/lang/Object;)Ljava/lang/StringBuilder;" not in dump
                or any(actual.rglob("*stringConcat*.class"))):
            raise AssertionError("Expected StringBuilder overloads and no generated concat class")
        for name, wanted in OPCODES.items():
            got = method_opcodes(dump, name)
            if got != wanted:
                raise AssertionError(f"{name}: expected {wanted}, got {got}")
        actual_debug = run(javac.with_stem("javap"), "-v", "-p", actual / "AssemblerCases.class")
        reference_debug = run(javac.with_stem("javap"), "-v", "-p", reference / "AssemblerCases.class")
        local_rows = r"^\s*(\d+)\s+(\d+)\s+(\d+)\s+(final(?:Wide|Generic)Local)\s+(\S+)\s*$"
        expected_rows = sorted(re.findall(local_rows, reference_debug, re.M))
        actual_rows = sorted(re.findall(local_rows, actual_debug, re.M))
        if len(expected_rows) != 3 or actual_rows != expected_rows:
            raise AssertionError(f"Final local debug ranges: expected {expected_rows}, got {actual_rows}")
        check_nested_access_and_method_handles(compiler, javac, env, root)
        check_implicit_arrays(compiler, javac, env, root)
        check_implicit_collections(compiler, javac, env, root)
        check_implicit_records(compiler, javac, env, root)
        check_structure_bindings(compiler, javac, env, root)
        check_variable_shadowing(compiler, javac, env, root)
        check_local_functions_and_type_aliases(compiler, javac, env, root)
        check_optimizations(compiler, javac, env, root)
        check_jni_headers(compiler, javac, env, root)
    print(f"{len(CASES)} cases, {len(result)} results, and {len(OPCODES)} exact bytecode checks passed")


if __name__ == "__main__":
    main()
