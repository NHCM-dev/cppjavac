# Some compiler implementation
This document records some implementation specifications for some compiler behaviors.
## String concat
For string concat, such as `strMethod() + strMethod2()`, cppjavac will construct a `StringBuilder` instance and put all the element in the `.append(X)` chain. If the strings are all constant value, compiler will fold them into calculated value.  
 
Source:  
```java
String result = a() + b() + "c";
String result2 = "Hello" + " " + "World!";
```
After lowering transforming:  
```java
String result = new StringBuilder().append(a()).append(b()).append("c").toString();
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
## Goto
The goto extension of cppjavac is implemented with the JVM `goto` instruction. The compiler resolves each jump to a unique label and includes the jump in flow analysis. This checks whether local variables have been initialized on all paths that reach the label. If a jump leaves a `try` block with a `finally` block, the `finally` block is executed before the jump reaches its target.
## Implicit new collection
The target type determines which collection to construct and how to insert the values.

* `Collection<E>` and `List<E>` use `ArrayList<E>`. Each value is passed to `Collection.add(E)`.
* `Set<E>` uses `LinkedHashSet<E>` and also calls `Collection.add(E)`.
* `Map<K, V>` uses `LinkedHashMap<K, V>` and calls `Map.put(K, V)` for each pair.
* `Map.Entry<K, V>` uses `AbstractMap.SimpleEntry<K, V>` and passes the two values to its constructor.

For a nonempty list, the compiler uses an initial capacity when the selected implementation supports it. For `ArrayList` it uses the number of values. For hash-based collections it also accounts for the load factor. The compiler evaluates and inserts values in the order they appear in the list.
## Implicit new record
A braced list is lowered to a call to the canonical constructor. With named components, the compiler evaluates the values in the order they are written and passes them to the constructor in component declaration order.

Source:
```java
Point point = {.y = readY(), .x = readX()};
```
After lowering transforming:
```java
int y = readY();
int x = readX();
Point point = new Point(x, y);
```
## Structure binding
The value on the right is evaluated once and stored in a temporary variable. The compiler reads each element, component, or field from the temporary and assigns it to a local variable. In an enhanced `for` loop, the bindings are initialized from the current element on each iteration.

Source:
```java
auto [key, value] = readEntry();
```
After lowering transforming:
```java
Map.Entry<String, Integer> entry = readEntry();
String key = entry.getKey();
Integer value = entry.getValue();
```
## Local function
A local function is lowered to a synthetic method in the enclosing class. The compiler adds the captured variables before the written parameters and passes their values at each call. A call from another local function passes the captures required by the called function. The compiler checks that captured local variables are initialized before the call.

Source:
```java
static int sum(int start, int count) {
    int add(int n) {
        if (n == 0) return start;
        return n + add(n - 1);
    }
    return add(count);
}
```
After lowering transforming:
```java
static int sum(int start, int count) {
    return addImpl(start, count);
}

// The synthetic method name is shown as addImpl.
private static int addImpl(int start, int n) {
    if (n == 0) return start;
    return n + addImpl(start, n - 1);
}
```