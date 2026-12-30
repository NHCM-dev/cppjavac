# Optimizations

This document records the compiler optimizations available in cppjavac and how to enable them.  
The definitions is at [Optimization.h](../src/main/core/def/Optimization.h).  
To list all the optimizations available for the compiler, use `javac --list-optimizations`. To enable any optimization, use `javac -opt:<optimization>`.

All optimizations are enabled by default. Use `--no-optimization` to clear them. `--no-optimizations` also works. Put `-opt:` options after it to enable only those optimizations.

## Constant folding
Default: **ON**  
CLI arguments: `-opt:constant-folding`  

Replace constant operations and conversions with their calculated value. For example, `3 + 4` becomes `7`.

## Constant propagation
Default: **ON**  
CLI arguments: `-opt:constant-propagation`  

Replace reads of constant local variables with their value. The original variable declaration is still present.

## Constant field inlining
Default: **ON**  
CLI arguments: `-opt:constant-field-inlining`  

Replace reads of `static final` constant fields with their value. With the optimization disabled, reads of static constants in their declaring class use `getstatic`. Constant references across classes still use their value so that reading them does not initialize the declaring class. The `ConstantValue` attribute still supplies the field's initial value before the static initializer runs. [Java Language Specification §12.4.1](https://docs.oracle.com/javase/specs/jls/se25/html/jls-12.html#jls-12.4.1)

## Control flow
Default: **ON**  
CLI arguments: `-opt:control-flow`  

Remove branches and paths that a constant condition cannot reach. With the optimization disabled, the condition is evaluated and the conditional branch is emitted. If an impossible edge would make a local variable uninitialized or let a non-void method fall through, the compiler guards that edge to keep the bytecode verifiable.

## Local updates
Default: **ON**  
CLI arguments: `-opt:local-updates`  

Use `iinc` for eligible integer updates and omit temporary values and discarded assignment results where possible.

## String concatenation
Default: **ON**  
CLI arguments: `-opt:string-concatenation`  

Combine successive string additions into one `StringBuilder` append chain. With the optimization disabled, each addition is lowered separately. Constant string expressions retain their interned identity. [Java Language Specification §15.29](https://docs.oracle.com/javase/specs/jls/se25/html/jls-15.html#jls-15.29)

## Inline default arguments
Default: **ON**  
CLI arguments: `-opt:inline-default-arguments`  

Insert eligible default arguments at the call site. With the optimization disabled, the compiler evaluates default arguments through a synthetic forwarding method.

## Inline immediate lambdas
Default: **ON**  
CLI arguments: `-opt:inline-immediate-lambdas`  

Call the implementation directly when an eligible lambda or method reference is created and called in the same expression. With the optimization disabled, the compiler creates the adapter and calls its functional interface method.

Constant expressions are still checked and evaluated where Java requires a compile-time value, including switch labels, annotation values and constant field initializers.
