# Some compiler implementation
This document records some implementation specifications for some compiler behaviors
## String concat
For string concat, such as `strMethod() + strMethod2()`, cppjavac will construct a `StringBuilder` instance and put all the element in the `.append(X)` chain. If the strings are all constant value, compiler will fold them into calculated value.  
 
Source:  
```java
String result = a() + b() + "c";
String result2 = "Hello" + " " + "World!";
```
After lowering transforming:  
```java
String result = new StringBuilder().append(a()).append(b()).append("c");
String result2 = "Hello World!";
```
## Default parameter
Absent parameter pass in Method calls towards methods that have declared with default parameter, will be filled with the default parameter value in callee.  

Source:
```java
method();
method(List.class);

static String method(Class<?> arg = String.class) {
    return arg.getName();
}
```
After lowering transforming:
```java
method(String.class);
method(List.class);

static String method(Class<?> arg) {
    return arg.getName();
}
```