# Optimizations

This document records the compiler optimizations available in cppjavac and how to enable them.  
The definitions is at [Optimization.h](../src/main/core/def/Optimization.h).  
To list all the optimizations available for the compiler, use `javac --list-optimizations`. To enable any optimization, use `javac -opt:<optimization>`.

## Constant array inline

Optimization `ArrayInline`\
CLI arguments `-opt:array-inline`, `--optimization:array-inline`\

This optimization will inline array initializations with only constant value into static final fields into the class where the array is referenced. The original initialization expression will be replaced by a `clone()` method call of the inlined array field.  

Source:  
```java
int[] values = {1, 2, 3};
```
After:  
```java
private static final int[] cppjavac-array-0 = new int[]{1, 2, 3};

int[] values = cppjavac-array-0.clone();
```
