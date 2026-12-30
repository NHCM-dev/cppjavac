# Warnings

This document records the compiler warnings available in cppjavac and how to use them.
The definitions are in [Warning.def](../src/main/core/def/Warning.def) and the option parser is in [Warning.cpp](../src/main/core/def/Warning.cpp).
Use `javac --list-warnings` to print the names, groups and defaults for your build.

## CLI arguments

The examples use the cppjavac executable named `javac`. Each warning ends with its option name, for example `[-Wunchecked]`.
Warnings are reported during compilation and inspection, including with `--no-output`.

| Argument | Effect |
| --- | --- |
| `-Wall` | Enable all 37 Java warning categories, including the nine enabled by default. |
| `-Wextra`, `-W` | Enable the 33 additional cppjavac checks. |
| `-Weverything` | Enable both groups. |
| `-Wunused` | Enable all five `unused-*` checks. |
| `-W<name>`, `-Wno-<name>` | Enable or disable one warning or group. |
| `-Wno-everything`, `-Wnone`, `-w` | Disable all warnings. Later options can enable them again. |
| `-Werror`, `-Wno-error` | Set or clear the general policy of treating warnings as errors. |
| `-Werror=<name>` | Enable a warning or group and treat it as an error. |
| `-Wno-error=<name>` | Keep the named warning or group at warning severity if enabled. |

```sh
javac -Wall -Wextra -Wno-unused-parameter Test.java
javac -Wall -Werror -Wno-error=deprecation Test.java
javac -Wno-everything -Werror=unchecked -Wrawtypes Test.java
javac --inspect --no-output -Weverything Test.java
```

Switches are processed from left to right, including arguments from an `@file`. Enablement and severity are independent.
The last enable or disable operation for a check wins. For example, `-Wall -Wno-serial` disables the serial check, and `-Wno-serial -Wall` enables it.
A named severity overrides the general policy in either order. `-Wno-error=serial` alone leaves the check disabled.
A promoted warning counts as an error, gives a nonzero exit status and prevents writing output files.
Invalid warning options are command-line errors. Use `-w` in place of the removed `--nowarn`.

The Java names follow the [JDK 25 javac warning categories](https://docs.oracle.com/en/java/javase/25/docs/specs/man/javac.html).
The checks below describe cppjavac's coverage. Their triggers and defaults can differ from the JDK.
The aliases `synchronization`, `deprecated-declarations`, `division-by-zero` and `implicit-fallthrough` select
`identity`, `deprecation`, `divzero` and `fallthrough`, respectively. `-Wempty-body` selects both `empty` and `empty-loop`.

## Suppressing a warning

Use the name without the `-W` prefix in `@SuppressWarnings`. Suppression applies to the annotated declaration and its contents.
It takes effect before promotion to errors. `"all"` suppresses every category, including the extra checks.
Options and search paths belong to the compilation as a whole and cannot be suppressed on a Java declaration.

```java
import java.util.List;

class Legacy {
    @SuppressWarnings({"rawtypes", "unchecked"})
    static void append(List values) {
        values.add("item");
    }

    static void another(List values) {  // -Wrawtypes still applies here
        values.clear();
    }
}
```

## Deprecation and removal
**Default** ON

**CLI arguments** `-Wdeprecation`, `-Wremoval`

Check references to deprecated types, constructors, fields and methods. The compiler reads source annotations and the
`Deprecated` attribute and annotation metadata from dependencies. A declaration marked for removal uses the separate
`removal` category, so an exemption for ordinary deprecation can coexist with `-Werror=removal`.

```java
class OldApi {
    @Deprecated static void read() {}
    @Deprecated(forRemoval = true) static int count;
}
class Client {
    int load() {
        OldApi.read();        // -Wdeprecation
        return OldApi.count;  // -Wremoval
    }
}
```

## Raw types and unchecked operations
**Default** ON for `unchecked`, OFF for `rawtypes`

**CLI arguments** `-Wunchecked`, `-Wrawtypes`

A raw type omits the type arguments of a generic declaration. An unchecked operation loses a guarantee about
the element type. Each operation has its own diagnostic, even if the raw declaration was suppressed.

```java
List raw = new ArrayList();                 // -Wrawtypes on both type uses
raw.add("text");                           // -Wunchecked
List<Integer> numbers = raw;               // -Wunchecked
List<String> strings = (List<String>) obj; // -Wunchecked when obj has type Object
```

Keep the element type when constructing the collection. Use an unbounded wildcard to read a collection of unknown element type.

```java
List<String> words = new ArrayList<>();
words.add("text");
List<?> values = words;
```

## Generic varargs
**Default** ON for `unchecked`, OFF for `varargs`

**CLI arguments** `-Wunchecked`, `-Wvarargs`

A non-reifiable element type can cause heap pollution. The compiler checks varargs declarations, generic array creation
at source call sites, redundant `@SafeVarargs` and direct returns of a non-reifiable varargs array.

```java
static <T> void collect(T... values) {}                  // -Wunchecked
@SafeVarargs static <T> T[] leak(T... v) { return v; }   // -Wvarargs
@SafeVarargs static void print(String... values) {}      // -Wvarargs
```

## Arithmetic and casts

| CLI argument | Default | Example or condition |
| --- | --- | --- |
| `-Wdivzero` | **ON** | `x / 0`, `x %= ZERO` with an integral constant zero divisor. Floating-point division is excluded. |
| `-Wstrictfp` | **ON** | Explicit `strictfp` with a source level of 17 or later. |
| `-Wcast` | OFF | `(int) n` when `n` already has type `int`. |
| `-Wlossy-conversions` | OFF | `int n = 0; n += 2.5;` implicitly narrows the result. |

## Control flow and resources
**Default** OFF

**CLI arguments** `-Wempty`, `-Wfallthrough`, `-Wfinally`, `-Wtry`

```java
if (ready);                  // -Wempty
switch (n) {
    case 1: work();
    case 2: finish(); break; // -Wfallthrough
}
try (StringReader r = new StringReader(text)) {
    work();                  // -Wtry if r is never referenced
} finally {
    return;                  // -Wfinally
}
```

The fallthrough check skips empty label groups and arrow rules. The completion checks recognize explicit jumps,
returns, throws and branches where both arms exit. An explicit `close()` on a resource managed by the try also triggers `-Wtry`.

## Class and method declarations
**Default** OFF

| CLI argument | Example or condition |
| --- | --- |
| `-Wauxiliaryclass` | A type declared in another input file whose filename does not match the type name. |
| `-Widentity` | `synchronized (boxedInteger)` or synchronization on another known value-based class. |
| `-Woverloads` | Overloads differing in one functional interface parameter with the same lambda arity. |
| `-Woverrides` | Declaring `equals(Object)` without `hashCode()`, or changing varargs on an inherited signature. |
| `-Wserial` | A serializable class omits `serialVersionUID` or declares it with a type or modifiers other than `static final long`. |
| `-Wstatic` | Accessing a static field or method through an instance such as `obj.reset()`. |
| `-Wthis-escape` | A constructor calls an overridable method on this instance or passes `this` as a call argument. |

## Comments and text blocks
**Default** OFF

**CLI arguments** `-Wdep-ann`, `-Wdangling-doc-comments`, `-Wtext-blocks`

```java
/** Previous documentation. */   // -Wdangling-doc-comments
/** @deprecated Use read(). */
void oldRead() {}                 // -Wdep-ann
```

The documentation checks look for adjacent Javadoc comments and a missing `@Deprecated` annotation.
Text blocks are available from Java 15. `-Wtext-blocks` checks trailing whitespace and mismatched tabs and spaces
in their indentation. Use the escape `\s` to preserve a space at the end of a line.

## Modules, dependencies and compiler options

| CLI argument | Default | What is checked |
| --- | --- | --- |
| `-Wincubating` | **ON** | A dependency on a module under `jdk.incubator.`. |
| `-Wpreview` | **ON** | A dependency with the preview class file marker or a preview API annotation. This flag does not enable preview syntax. |
| `-Wrestricted` | **ON** | A call to an API marked with the JDK restricted annotation. |
| `-Woutput-file-clash` | **ON** | Binary class names differing only in ASCII letter case. |
| `-Wclassfile` | OFF | Invalid minor version for a modern class file or malformed API annotation metadata. |
| `-Wexports` | OFF | An exported API exposes a source type outside the module's public exports. |
| `-Wmissing-explicit-ctor` | OFF | A public or protected class in an exported package has only an implicit constructor. |
| `-Wmodule` | OFF | A module name component ends in a digit, as in `app2.core`. |
| `-Wopens` | OFF | An opened package has no source classes in the current module inputs. |
| `-Woptions` | OFF | Different source and target levels were selected without `--release`. |
| `-Wpath` | OFF | A class path or module path entry is missing or an archive cannot be read. |
| `-Wprocessing` | OFF | A path entry contains an annotation processor service. cppjavac detects the service but does not run processors. |
| `-Wrequires-automatic` | OFF | `requires` names an automatic module. |
| `-Wrequires-transitive-automatic` | OFF | `requires transitive` names an automatic module. |

## Unused declarations and shadowing
**Default** OFF

**CLI arguments** `-Wunused`, `-Wshadow`

`-Wunused` controls `-Wunused-variable`, `-Wunused-parameter`, `-Wunused-field`, `-Wunused-method` and `-Wunused-import`.
The field and method checks apply to private members. The import check considers explicit type imports.
Usage is based on resolved references in this compilation. Reflection and calls from external tools may require local suppression.

```java
class Counter {
    private int count;           // -Wunused-field
    private void set(int count) { // -Wunused-method and -Wshadow
        int copy = count;        // -Wunused-variable
    }
}
```

## Additional cppjavac checks
**Default** OFF

**CLI arguments** `-Wextra` or any individual name below

These checks focus on common mistakes and code that deserves a second look. Some are deliberately stylistic.
For example, use `-Wextra -Wno-broad-catch -Wno-float-equality` to leave those two decisions to the programmer.

| CLI argument | Example or condition |
| --- | --- |
| `-Wself-assign` | `count = count;` names the same variable on both sides. |
| `-Wself-comparison` | `i < i` compares a non-floating variable with itself. |
| `-Wstring-comparison` | `name == "admin"` compares String references. |
| `-Warray-equals` | `a.equals(b)` on an array. Consider `Arrays.equals(a, b)`. |
| `-Warray-to-string` | `a.toString()` on an array. Consider `Arrays.toString(a)`. |
| `-Wequals-null` | `value.equals(null)` instead of `value == null`. |
| `-Wnull-dereference` | `((String) null).length()`. This check looks for a literal null receiver. |
| `-Wignored-result` | Discarding the result of selected String methods such as `s.trim();`. |
| `-Wthread-run` | Calling `Thread.run()` directly executes the code on the current thread. |
| `-Wshift-count` | `n << 32` for an int, or a negative shift distance. |
| `-Winteger-division` | `double average = sum / count;` where both operands are integral. |
| `-Wnegative-array-size` | `new int[-1]` with a negative constant dimension. |
| `-Wfloat-equality` | `ratio == 0.1` tests exact equality. |
| `-Wempty-catch` | `catch (IOException e) {}` discards an exception. |
| `-Wbroad-catch` | Catching `Exception` or `Throwable`. |
| `-Wempty-loop` | `while (ready);` has an empty statement as its body. |
| `-Wempty-block` | An empty block in an if or else branch. |
| `-Wconstant-condition` | A constant if condition or ternary test. |
| `-Wassignment-condition` | `if (ready = true)` assigns inside the condition. |
| `-Wboolean-comparison` | `if (ready == true)` compares against a boolean literal. |
| `-Wnested-conditional` | `ok ? (ready ? a : b) : c` nests ternary expressions. |
| `-Wswitch-default` | A switch statement omits a default label. |
| `-Wswitch-enum` | An enum switch omits an explicit constant, even if there is a default label. |
| `-Wredundant-import` | A duplicate import or an explicit type import from the current package or `java.lang`. |
| `-Wredundant-semicolon` | A standalone empty statement inside a block. |
| `-Wmissing-override` | A method with a matching inherited signature lacks `@Override`. |
| `-Wunknown-suppression` | A name in `@SuppressWarnings` is unknown to cppjavac. Other tools can define their own names. |

## Testing

Run the [warning tests](../tests/warnings_smoke.py) with Python 3 and a JDK supporting `--release 8` and `--release 21`.

```sh
python tests/warnings_smoke.py <cppjavac-executable> <jdk-javac-executable>
```
