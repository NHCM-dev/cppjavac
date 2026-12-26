# Extensions
This document records some compiler extension defined by cppjavac, and the usages of them.  
The definition is at [Extension.h](../src/main/core/def/Extension.h).  
To list all the extensions available for the compiler, use `javac --list-extensions`. To enable any extension, use `javac -ex:<extension>`.
## Illegal identifiers
Default: **ON**  
Extensions: `AllowKeywordIdentifiers`, `AllowNumericStartIdentifiers`  
CLI arguments: `-ex:keyword-identifiers`, `-ex:numeric-start-identifiers`  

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
## Method default parameters
Default: **ON**  
Extensions: `AllowDefaultParameters`  
CLI arguments: `-ex:default-parameters`  

This extension allows source code to define default parameter value expression for methods. So when calling methods with default parameter, absent of defined default parameter slot is allowed. The default value expression can be method call, field reference, constant value, or class literal. Default parameter cannot be defined before none default parameter or varargs.  

Put a variable initialization after method parameter declaration to define a default parameter:  
```java
// Defining a default parameter
public static void method1(String arg = defaultMessage()) {
    System.out.println(arg);
}
public static String defaultMessage() {
    return "Hello, World!"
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
CLI arguments: `-ex:goto`  

Java keep goto as a reserved keyword and there is no usage of it. By enabling `AllowGoto` extension in cppjavac, source code will be able to use goto <label> to jump to any label defined in the method scope. goto statement cannot jump to codes where it referenced unreachable member or uninitialized member, compiler will evaluate the statements that getting skipped.  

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
CLI arguments: `-ex:public-class-name-mismatch`, `-ex:multiple-public-classes`  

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
## Unchecked throws
Default: **ON**  
Extensions: `AllowUncheckedThrows`  
CLI arguments: `-ex:unchecked-throws`  

In original Java, some throw statement with specific types of `Throwable` values will require a catch or explicit method `throws` declaration. Otherwise, javac will mark it as error. By enabling `AllowUncheckedThrows` extension, these errors will be ignored. Eventually the exception is still going to be thrown by JVM.  

Before:
```java
void method() // Illegal, there is no catch block or throws declaration in the callee method
{
    Files.writeAllBytes(XXX); // This method originally throws an IOException
}
```
After:
```java
void method() // Legit
{
    Files.writeAllBytes(XXX);
}
```
## Implicit new array
Default: **ON**  
Extensions: `AllowImplicitNewArray`  
CLI arguments: `-ex:implicit-new-array`

Initialize array without writing `new` keyword and assigning type, so with only basrced list. Compiler will determine the type of the initialized array based on assigning variable or method calling parameter type. Eventually the initialization is equals to `new XXX[]{}`.  

Before:
```java
int values = {1, 2, 3}; // Legit
values = {1, 2, 3};     // Illegal
```
After:
```java
int values = {1, 2, 3}; // Legit
values = {1, 2, 3};     // Legit
```