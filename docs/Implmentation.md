# Some compiler implementation
This document records some implementation specifications for some compiler behaviors
## String concat
For string concat, such as `strMethod() + strMethod2()`, cppjavac will create a static method called `cppjavac-concatStringA(String[] strs)` in an auto-generated class and call it when any string concat is demanded. The implementation is to calculate the total length of the string elements passed in as arguments, allocate a `char[]` with the length, copy data from old string to the `char[]`, then construct a string with the `char[]` and return it as the result.  
 
Source:  
```java
String result = a() + b() + "c";
```
After lowering transforming:  
```java
String result = cppjavac-stringConcat.cppjavac-concatStringA(new String[]{a(), b(), "c"});
```
## Default parameter
Absent parameter pass in Method calls towards methods that have declared with default parameter, will be replaced with a bridge method that is calling the original assigned method  with default parameter passed.  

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
cppjavac-default-XXX()
method(List.class);

static String method(Class<?> arg = String.class) {
    return arg.getName();
}

public static String cppjavac-default-XXX() {
    Class<String> clazz = String.class;
    return Test.method(clazz);
}
```