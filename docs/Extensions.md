# Extensions
This document records some compiler extension defined by cppjavac, and the usages of them.  
The definition is at [Extension.h](../src/main/core/def/Extension.h).  
To list all the extensions available for the compiler, use `javac --list-extensions`. To enable any extension, use `javac -ext:<extension>`.
Use `--no-extensions` to clear the enabled extensions. Put any `-ext:` options after it to enable only those extensions.
## Illegal identifiers
Default: **ON**  
Extensions: `AllowKeywordIdentifiers`, `AllowNumericStartIdentifiers`  
CLI arguments: `-ext:keyword-identifiers`, `-ext:numeric-start-identifiers`  

These extensions allows source code to name local variable, field, method, class using Java keywords or naming starts with numbers.  

Before:
```java
String class = "";          // Illegal identifier
byte 1b = 0xAA;             // Illegal identifier
private void default();     // Illegal identifier
```
After:
```java
long int = 1L;              // Legit
byte 1b = 0xAA;             // Legit
private void new();         // Legit
```
## AutoAsVar
Default: **ON**  
Extensions: `AllowAutoAsVar`  
CLI arguments: `-ext:auto-as-var`  

Basically replace `var` with keyword `auto`  
```java
var value = 1;
auto value2 = "String";
```
## Method default parameters
Default: **ON**  
Extensions: `AllowDefaultParameters`  
CLI arguments: `-ext:default-parameters`  

This extension allows source code to define default parameter value expression for methods. So when calling methods with default parameter, absent of defined default parameter slot is allowed. The default value expression can be method call, field reference, constant value, or class literal. Default parameter cannot be defined before none default parameter or varargs.  

Put a variable initialization after method parameter declaration to define a default parameter:  
```java
// Defining a default parameter
public static void method1(String arg = defaultMessage()) {
    System.out.println(arg);
}
public static String defaultMessage() {
    return "Hello, World!";
}
```
Calling method with default parameter:  
```java
message();
message("How is your day?");

public static void message(String arg = "Hi!") {
    System.out.println(arg);
}
```
## Goto
Default: **ON**  
Extensions: `AllowGoto`  
CLI arguments: `-ext:goto`  

Java keeps `goto` as a reserved keyword. By enabling `AllowGoto` in cppjavac, source code can use `goto <label>` to jump to a unique label in the same method. A jump can pass over a local variable declaration. The skipped initializer does not run, so the local must be assigned before it is read. A jump into a `try` or `synchronized` block is illegal.

Before:
```java
goto LABEL; // Illegal
String noneUsedStr = "";
LABEL:
{
    // code
}
```
After:
```java
goto LABEL; // Legit
String noneUsedStr = "";
LABEL:
{
    // code
}
```
## Public top-level class declaration
Default: **ON**  
Extensions: `AllowPublicClassNameMismatch`, `AllowMultiplePublicClasses`  
CLI arguments: `-ext:public-class-name-mismatch`, `-ext:multiple-public-classes`  

Java does not allow declaring public top-level class in source file with different name than it or declaring multiple public top-level class in one source file. By enabling these extensions, source code can declare any public top-level class in any source file or declare multiple public top-level class in one source file.  

Before:
```java
ClassA.java

public ClassB {} // Illegal

ClassC.java

public ClassC {}
public ClassD {} // Illegal
```
After:
```java
Class A.java

public ClassB {} // Legit

ClassC.java

public ClassC {}
public ClassD {} // Legit
```
## Variable shadowing
Default: **OFF**  
Extensions: `AllowVariableShadowing`  
CLI arguments: `-ext:variable-shadowing`  

A local declaration in an inner scope can reuse the name of an enclosing local variable or parameter. References resolve to the inner variable from its declaration to the end of its scope. The two variables use separate JVM local slots. Declaring the same name twice in one scope still produces a duplicate declaration error.

```java
int value = 1;
{
    long value = 2L;
    System.out.println(value); // 2
}
System.out.println(value); // 1
```
## Unchecked throws
Default: **ON**  
Extensions: `AllowUncheckedThrows`  
CLI arguments: `-ext:unchecked-throws`  

In original Java, some throw statement with specific types of `Throwable` values will require a catch or explicit method `throws` declaration. Otherwise, javac will mark it as error. By enabling `AllowUncheckedThrows` extension, these errors will be ignored. Eventually the exception is still going to be thrown by JVM.  

Before:
```java
void method(java.nio.file.Path path) // Illegal, IOException must be caught or declared
{
    java.nio.file.Files.readAllBytes(path);
}
```
After:
```java
void method(java.nio.file.Path path) // Legit
{
    java.nio.file.Files.readAllBytes(path);
}
```
## Implicit new array
Default: **ON**  
Extensions: `AllowImplicitNewArray`  
CLI arguments: `-ext:implicit-new-array`

Initialize array without writing `new` keyword and assigning type, so with only braced list. Compiler will determine the type of the initialized array based on assigning variable or method calling parameter type. Eventually the initialization is equals to `new XXX[]{}`.  

Before:
```java
int[] values = {1, 2, 3}; // Legit
values = {1, 2, 3};       // Illegal
```
After:
```java
int[] values = {1, 2, 3}; // Legit
values = {1, 2, 3};       // Legit
```
## Implicit new collection
Default: **ON**  
Extensions: `AllowImplicitNewCollection`  
CLI arguments: `-ext:implicit-new-collection`  

Initialize a collection with a braced list, just like `std::initializer_list` in C++. The target type determines the collection and its element types. `Collection<E>` and `List<E>` use `ArrayList<E>`, `Set<E>` uses `LinkedHashSet<E>`, and `Map<K, V>` uses `LinkedHashMap<K, V>`. A concrete collection class can also be used if it has an accessible no-argument constructor and supports inserting the given elements.

For a map, put each key and value in an inner braced list. For a single `Map.Entry<K, V>`, put the key and value directly in the list.

Examples:  
```java
List<String> list = {"Apple", "Banana", "Orange"};
Set<String> set = {"Apple", "Banana", "Apple"};
Map<Integer, String> map = {
    {1, "1"},
    {2, "2"}
};
Map.Entry<Integer, String> entry = {1, "1"};
```
## Implicit new record
Default: **ON**  
Extensions: `AllowImplicitNewRecord`  
CLI arguments: `-ext:implicit-new-record`  

Initialize a record with a braced list, just like initializing a `struct` in C. Values can be written in component order or assigned by name with `.name = value`. A named list must initialize each component once. The expressions are evaluated in the order they are written, then passed to the canonical constructor in component order. The record must have an available canonical constructor.

Examples:  
```java
// Point is a compiled record with components int x and int y.

Point p1 = {11, 22};
Point p2 = {
    .y = 44,
    .x = 33
};
```
## Structure binding
Default: **ON**  
Extensions: `AllowStructureBinding`  
CLI arguments: `-ext:structure-binding`  

Use `auto [a, b]` to declare local variables from an array, a record, a class with accessible instance fields, or a `Map.Entry<K, V>`. Arrays are read by index and must have the same length as the binding list. Records are read in component order. Ordinary classes are read in declared instance field order, excluding inherited and static fields. A map entry gives the key first and the value second. The same syntax can be used in an enhanced `for` loop.

Use `const auto` to disallow assignment to the new variables. Assigning to a binding does not change the original array or object.

Examples:
```java
// Point is a compiled record with components int x and int y.
class Pair {
    String name = "Alice";
    String age = "22";
}

int[] array = new int[]{1, 2, 3};
auto [one, two, three] = array;
System.out.println(one); // "1"

auto [x, y] = new Point(4, 7);
System.out.println(x + ", " + y); // "4, 7"

auto [a, b] = new Pair();
System.out.println(a + " is " + b + " years old"); // "Alice is 22 years old"

Map<String, Integer> map = {{"one", 1}};
for (auto [str, num] : map.entrySet())
{
    System.out.println("K: " + str + " | V: " + num);
}
```
## Local function
Default: **ON**  
Extensions: `AllowLocalFunctions`  
CLI arguments: `-ext:local-functions`  

This extension allows source code to define a function inside a block with the same syntax as a method. The function can be called from its declaration to the end of the enclosing block. It can call itself and use final or effectively final local variables and parameters from the enclosing scope. The compiler turns the function into a synthetic method and passes captured variables as arguments.

Examples:  
```java
int sum(int start, int count) {
    int add(int n) {
        if (n == 0) return start;
        return n + add(n - 1);
    }
    return add(count);
}
```
## Type alias
Default: **ON**  
Extensions: `AllowTypeAliases`  
CLI arguments: `-ext:type-aliases`  

This extension allows source code to define another name for a type using `using Name = Type;`. A type alias can be defined in a source file, a class body, or a block. The target can be a primitive type, reference type, array type, or another type alias. The compiler resolves the alias to its target type. A cycle between aliases is illegal.

Examples:  
```java
using IntegerList = java.util.List<Integer>;
using Size = int;

IntegerList values = new java.util.ArrayList<Integer>();
Size size = values.size();
```
