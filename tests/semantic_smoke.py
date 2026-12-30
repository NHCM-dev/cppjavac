"""Compare semantic acceptance with javac and exercise lowering and binding through the CLI."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import re
from pathlib import Path
import subprocess
import tempfile
import zipfile

CASES = [
    (
        "generic-this-and-qualified-this",
        "class Test<T> { Test<T> self(){return this;} class Inner { Test<T> parent(){return Test.this;} } }",
        [],
    ),
    (
        "generic-this-remains-invariant",
        "class Test<T> { Test<String> self(){return this;} }",
        ["cannot return"],
    ),
    (
        "diamond-inside-own-generic-class",
        "class Test<T> {Test(T[] a){} Test<T> copy(T[] a){return new Test<>(a);} "
        "Test<String> other(String[] a){return new Test<>(a);}}",
        [],
    ),
    (
        "diamond-in-generic-class-can-change-argument",
        "class Test<T> {Test(T x){} Test<Test<T>> nest(){return new Test<>(this);}}",
        [],
    ),
    (
        "recursive-method-with-captured-wildcard",
        "import java.util.*; class Test { <T> void visit(List<T> xs, Comparator<? super T> c){visit(xs,c);} }",
        [],
    ),
    (
        "overload-specific-array-versus-inferred-type",
        "class Test {static <T> String f(T x,T y){return null;} static int f(Object[] x,Object[] y){return 0;} "
        "int call(Object[] a){return f(a,a);}}",
        [],
    ),
    (
        "recursive-overload-specific-list",
        "import java.util.*; class Test {<T> String f(List<?> xs,T x){return null;} "
        "<T> int f(Iterable<?> xs,T x){String s=f((List<?>)xs,x);return 1;}}",
        [],
    ),
    (
        "reference-equality-with-capture",
        "import java.util.*; class Test<T> {boolean f(List<?> xs,T t){return xs.get(0)==t || t==this;}}",
        [],
    ),
    (
        "reference-equality-rejects-disjoint-bounds",
        "class Test<T extends Number> {boolean f(T n,String s){return n==s;}}",
        ["invalid operand types"],
    ),
    (
        "implicit-object-methods-on-interface-and-type-variable",
        "interface I { boolean equals(String x); } class Test<T> { "
        "Class<? extends I> f(I i,T t){ if(i.equals(t)) t.toString(); i.hashCode(); return i.getClass(); } }",
        [],
    ),
    (
        "interface-does-not-inherit-protected-object-method",
        "interface I {} class Test { Object f(I i) throws Exception {return i.clone();} }",
        ["no applicable overload"],
    ),
    (
        "qualified-interface-member-and-inner-type-equality",
        "import java.util.*; interface Api {enum Flag{A} interface Token{Set<Flag> flags();}} "
        "class Test implements Api.Token {class Entry{} List<Entry> entries; List<Test.Entry> all = entries; "
        "public Set<Api.Flag> flags(){return null;} Set<Map.Entry<String,Integer>> f(Map<String,Integer> m){return m.entrySet();}}",
        [],
    ),
    (
        "inherited-platform-member-and-canonical-name",
        "import java.util.*; class Test extends HashMap<String, Integer> {"
        "SimpleEntry<String, Integer> copy(Map.Entry<String, Integer> e) {return new SimpleEntry<>(e);}"
        "java.util.AbstractMap.SimpleEntry<String, Integer> again(SimpleEntry<String, Integer> e) {return e;}}",
        [],
    ),
    (
        "inherited-generic-field-and-covariant-abstract-method",
        "class Base<T>{T value;} interface A{Number get(String s);} interface B{Integer get(String s);} "
        "interface Both extends A,B {} class Test extends Base<String>{Integer f(Both both){return both.get(value);}}",
        [],
    ),
    (
        "inherited-generic-field-rejects-wrong-value",
        "class Base<T>{T value;} class Test extends Base<String>{void f(){value=42;}}",
        ["incompatible types"],
    ),
    (
        "raw-member-parameter-and-return-erasure",
        "import java.util.*; class Box<T> { Box(T t,List<T> l){} Set<T> get(){return null;} } "
        "class Test {Set<String> f(List<String> l){Box b=new Box(1,l);return b.get();}}",
        [],
    ),
    (
        "raw-receiver-does-not-erase-nongeneric-superclass-members",
        "import java.util.*; class Base {List<String> values(){return null;}} class Box<T> extends Base {} "
        "class Test {List<Integer> f(Box b){return b.values();}}",
        ["cannot return"],
    ),
    (
        "raw-field-erases-parameterized-type",
        "import java.util.*; class Box<T> {List<T> values;} "
        "class Test {List<String> f(Box b){return b.values;}}",
        [],
    ),
    (
        "parameterized-member-still-checks-type-arguments",
        "import java.util.*; class Box<T>{void put(List<T> l){}} "
        "class Test {void f(Box<Integer> b,List<String> l){b.put(l);}}",
        ["no applicable overload"],
    ),
    (
        "annotation-override-matches-generic-and-object-methods",
        "interface Base<T> { void put(T x); } interface Other { @Override boolean equals(Object x); } "
        "class Test implements Base<String> { @java.lang.Override public void put(String x){} }",
        [],
    ),
    (
        "annotation-override-rejects-static-private-and-overload",
        "class Base { private void f(){} static void g(){} void h(int i){} } "
        "class Test extends Base { @Override void f(){} @Override static void g(){} @Override void h(){} }",
        ["method does not override or implement a method from a supertype"],
    ),
    (
        "annotation-name-resolution",
        "class Test { @Unknown int a; @String int b; }",
        ["cannot resolve 'Unknown'", "is not an annotation type"],
    ),
    (
        "annotation-values-and-defaults",
        "import java.lang.annotation.*; "
        "@interface Inner { int x() default 3; } enum Kind { FIRST } "
        "@interface A { Inner inner(); Kind kind(); Class<? extends Number> type(); byte[] value() default {1, 2}; } "
        "@A(inner=@Inner,kind=Kind.FIRST,type=int.class) class Test {}",
        [],
    ),
    (
        "annotation-rejects-missing-unknown-and-duplicate-elements",
        "@interface A { String name(); int value() default 1; } @A(value=1,value=2,other=3) class Test {}",
        ["is missing a value for 'name'", "duplicate annotation element 'value'", "has no element 'other'"],
    ),
    (
        "annotation-rejects-wrong-values",
        "enum K { A; static final K ALIAS = A; } @interface A { int number() default 0; K kind(); "
        "Class<? extends Number> type(); } "
        "@A(number=Test.n, kind=K.ALIAS, type=String.class) class Test { static int n=1; }",
        ["annotation value must be a constant, enum constant, class literal, or annotation"],
    ),
    (
        "annotation-rejects-invalid-element-type-and-target",
        "import java.lang.annotation.*; @Target(ElementType.METHOD) @interface A { Object value(); } "
        "class Test { @A(0) int x; }",
        ["invalid declaration of annotation element", "is not applicable here"],
    ),
    (
        "annotation-repeatable-and-type-use",
        "import java.lang.annotation.*; import java.util.*; "
        "@Target(ElementType.TYPE_USE) @interface T {} @Repeatable(Tags.class) @interface Tag {} "
        "@interface Tags { Tag[] value(); } @Tag @Tag class Test<@T X> { List<@T ? extends @T Number> x; }",
        [],
    ),
    (
        "annotation-rejects-duplicates-and-wrong-type-use",
        "import java.lang.annotation.*; import java.util.*; "
        "@Target(ElementType.FIELD) @interface A {} class Test { @A @A int x; List<@A String> y; }",
        ["duplicate annotation", "is not applicable here"],
    ),
    (
        "annotation-compiler-contracts",
        "@FunctionalInterface interface F { void f(); void g(); } class Test { @SafeVarargs void f(String... x){} }",
        ["is not a functional interface", "@SafeVarargs requires"],
    ),
    (
        "annotation-functional-interface-adapts-inherited-signatures",
        "interface A<T> { void f(T x); } interface B { void f(String x); } "
        "@FunctionalInterface interface C extends A<String>, B {} class Test { C c = value -> {}; }",
        [],
    ),
    (
        "annotation-repeatable-container-and-target-list",
        "import java.lang.annotation.*; @Target({ElementType.TYPE,ElementType.TYPE}) "
        "@Repeatable(Container.class) @interface A {} @interface Container { int value(); }",
        ["repeated annotation target", "invalid containing annotation"],
    ),
    (
        "annotation-safe-varargs-on-private-method-since-java-9",
        "class Test { @SafeVarargs private void f(String... args) {} }",
        [],
        "9",
    ),
    (
        "runtime-annotation-and-non-base-module",
        "import java.beans.Transient; import java.sql.Date; class Test { "
        "@Transient public Date getDate(){return Date.valueOf(\"2026-12-14\");} }",
        [],
    ),
    (
        "constructor-redundant-invocation-keeps-semantic-analysis-running",
        "class Test { Test(){super(); super();} @Override void f(){} }",
        ["redundant explicit constructor invocation", "method does not override"],
    ),
    (
        "throws-declaration-must-name-a-throwable",
        "class Test { <T extends String> void f() throws T {} }",
        ["is not a subtype of java.lang.Throwable"],
    ),
    (
        "enhanced-for-rejects-noniterable",
        "class Test {void f(int n){for(int x:n){}}}",
        ["invalid operand types for 'enhanced for'", "int"],
    ),
    (
        "enhanced-for-rejects-incompatible-array-element",
        "class Test {void f(String[] values){for(Integer x:values){}}}",
        ["java.lang.String", "cannot be converted", "java.lang.Integer"],
    ),
    (
        "enhanced-for-projects-generic-iterable-and-unboxes",
        "import java.util.*; class Test {void f(Collection<? extends Integer> values,byte[] bytes){for(long x:values){} for(int x:bytes){}}}",
        [],
    ),
    (
        "enhanced-for-rejects-incompatible-iterable-element",
        "import java.util.*; class Test {void f(List<String> values){for(Integer x:values){}}}",
        ["cannot be converted"],
    ),
    (
        "synchronized-rejects-primitive-monitor",
        "class Test {void f(){synchronized(1){}}}",
        ["invalid operand types for 'synchronized'"],
    ),
    (
        "synchronized-rejects-the-null-type",
        "class Test {void f(){synchronized(null){}}}",
        ["invalid operand types for 'synchronized'"],
    ),
    (
        "assert-rejects-void-detail",
        "class Test {void g(){} void f(){assert true:g();}}",
        ["invalid operand types for 'assert detail'", "void"],
    ),
    (
        "synchronized-and-assert-accept-valid-operands",
        'class Test {void f(Object lock,boolean ok){synchronized(lock){assert ok:"detail";}}}',
        [],
    ),
    (
        "reference-cast-rejects-unrelated-final-classes",
        "class Test {Integer f(String s){return (Integer)s;}}",
        ["cannot cast", "java.lang.String", "java.lang.Integer"],
    ),
    (
        "instanceof-rejects-unrelated-final-classes",
        "class Test {boolean f(String s){return s instanceof Integer;}}",
        ["invalid operand types for 'instanceof'"],
    ),
    (
        "instanceof-rejects-nonreifiable-generic-target",
        "import java.util.*; class Test {boolean f(Object x){return x instanceof List<String>;}}",
        ["invalid operand types for 'instanceof'"],
    ),
    (
        "reference-cast-rejects-conflicting-type-arguments",
        "import java.util.*; class Test {List<Integer> f(List<String> x){return (List<Integer>)x;}}",
        ["cannot cast"],
    ),
    (
        "reference-cast-rejects-incompatible-parameterizations-of-a-shared-supertype",
        "class Test {interface A<T>{} interface B extends A<String>{} interface C extends A<Integer>{} C f(B b){return (C)b;}}",
        ["cannot cast"],
    ),
    (
        "reference-cast-rejects-a-type-outside-the-captured-bound",
        "import java.util.*; class Test {List<String> f(List<? extends Number> x){return (List<String>)x;}}",
        ["cannot cast"],
    ),
    (
        "reference-cast-allows-narrowing-within-the-captured-bound",
        "import java.util.*; class Test {List<Integer> f(List<? extends Number> x){return (List<Integer>)x;}}",
        [],
    ),
    (
        "reference-casts-and-reifiable-instanceof-accept-compatible-types",
        "import java.util.*; class Test {String[] f(Object x){return (String[])x;} boolean g(Object x){return x instanceof List<?>;} Object h(Number n){return (Runnable)n;}}",
        [],
    ),
    (
        "reference-cast-can-narrow-before-unboxing",
        "class Test {int f(Number value){return (int)value;} long g(Integer value){return (long)value;}}",
        [],
    ),
    (
        "reference-cast-rejects-unboxing-followed-by-narrowing",
        "class Test {byte f(Integer value){return (byte)value;}}",
        ["cannot cast"],
    ),
    (
        "reference-cast-rejects-unrelated-unboxing-target",
        "class Test {int f(String value){return (int)value;}}",
        ["cannot cast"],
    ),
    (
        "explicit-lambda-grounds-a-wildcard-target-from-its-parameter",
        "import java.util.function.*; class Test {Predicate<? super Integer> p=(Number n)->true;}",
        [],
    ),
    (
        "explicit-lambda-rejects-a-type-outside-the-wildcard",
        "import java.util.function.*; class Test {Predicate<? super Integer> p=(String s)->true;}",
        ["lambda does not match"],
    ),
    (
        "explicit-lambda-grounds-a-wildcard-inherited-function",
        "class Test {interface Parent<T>{boolean test(T t);} interface Child<T> extends Parent<T>{} Child<? extends Number> f=(Integer n)->n.intValue()>0;}",
        [],
    ),
    (
        "generic-lub-retains-shared-parameterization",
        "import java.util.*; class Test {static <T> T first(T a,T b){return a;} List<? extends Number> f(List<Integer> a,List<Double> b){return first(a,b);}}",
        [],
    ),
    (
        "generic-lub-projects-different-implementations",
        "import java.util.*; class Test {static <T> T pick(T a,T b){return a;} List<? extends Number> f(ArrayList<Integer> a,LinkedList<Double> b){return pick(a,b);}}",
        [],
    ),
    (
        "generic-lub-keeps-parameterized-results-invariant",
        "import java.util.*; class Test {static <T> T pick(T a,T b){return a;} List<Number> f(List<Integer> a,List<Double> b){return pick(a,b);}}",
        ["cannot return"],
    ),
    (
        "instance-initializer-must-complete-normally",
        "class Test { { throw new IllegalStateException(); } }",
        ["initializer must be able to complete normally"],
    ),
    (
        "static-initializer-with-blank-final-must-complete-normally",
        "class Test {static final int x; static {throw new IllegalStateException();}}",
        ["initializer must be able to complete normally"],
    ),
    (
        "anonymous-initializer-must-complete-normally",
        "class Test {Object f() throws java.io.IOException{return new Object(){{throw new java.io.IOException();}};}}",
        ["initializer must be able to complete normally"],
    ),
    (
        "anonymous-initializer-in-lambda-must-complete-normally",
        "import java.io.*; class Test {interface F<E extends Exception>{void f() throws E;} static <E extends Exception> void use(F<E> f) throws E{} void f() throws IOException {use(()->{new Object(){ {throw new IOException();} };});}}",
        ["initializer must be able to complete normally"],
    ),
    (
        "initializer-can-complete-when-throw-is-conditional",
        "class Test {static boolean stop; static {if(stop) throw new IllegalStateException();}}",
        [],
    ),
    (
        "applicability-enclosing-target-instantiates-selected-method",
        'import java.util.*; class Test {static <T> List<T> pick(String x){return null;} static Integer pick(Object x){return 0;} List<String> f(){return pick("x");}}',
        [],
    ),
    (
        "applicability-incompatible-target-does-not-fall-back-to-less-specific-method",
        'import java.util.*; class Test {static <T> List<T> pick(String x){return null;} static Integer pick(Object x){return 0;} Integer f(){return pick("x");}}',
        ["cannot return"],
    ),
    (
        "applicability-target-does-not-break-an-ambiguity",
        'class Test {static <T> T pick(String x,Integer y){return null;} static Object pick(Integer x,String y){return null;} String f(){return pick(null,null);}}',
        ["ambiguous call"],
    ),
    (
        "applicability-reference-throws-does-not-remove-the-more-specific-method",
        'import java.io.*; class Test {interface Broad{String read() throws IOException;} interface Narrow extends Broad{String read();} static void use(Broad f){} static void use(Narrow f){} static String read() throws IOException{return "";} void f(){use(Test::read);}}',
        ["method reference"],
    ),
    (
        "applicability-explicitly-selects-a-reference-target-that-declares-the-exception",
        'import java.io.*; class Test {interface Broad{String read() throws IOException;} interface Narrow extends Broad{String read();} static void use(Broad f){} static void use(Narrow f){} static String read() throws IOException{return "";} void f(){Broad action=Test::read; use(action);}}',
        [],
    ),
    (
        "throws-constraint-collects-an-explicit-block-lambda-throw",
        'import java.io.*; class Test {interface Action<E extends Exception>{void run() throws E;} static <E extends Exception> void use(Action<E> a) throws E{a.run();} void f() throws IOException{use(()->{throw new IOException();});}}',
        [],
    ),
    (
        "throws-constraint-reports-an-exception-at-the-outer-invocation",
        'import java.io.*; class Test {interface Action<E extends Exception>{void run() throws E;} static <E extends Exception> void use(Action<E> a) throws E{a.run();} void f(){use(()->{throw new IOException();});}}',
        ["unhandled checked exception", "java.io.IOException"],
    ),
    (
        "throws-constraint-ignores-caught-exceptions-and-defaults-to-unchecked",
        'import java.io.*; class Test {interface Action<E extends Exception>{void run() throws E;} static <E extends Exception> void use(Action<E> a) throws E{a.run();} static void read() throws IOException{} void f(){use(()->{try{read();}catch(IOException ex){}});}}',
        [],
    ),
    (
        "throws-constraint-propagates-checked-exceptions-from-call-arguments",
        'import java.io.*; class Test {interface Work<T,E extends Exception>{T call() throws E;} static <T,E extends Exception> T use(Work<T,E> f) throws E{return f.call();} static int read() throws IOException {return 1;} String f() throws IOException{return use(()->String.valueOf(read()));}}',
        [],
    ),
    (
        "throws-constraint-inexact-reference-waits-for-input-and-result-types",
        'import java.io.*; import java.util.function.*; class Test {interface Work<A,R,E extends Exception>{R call(A a) throws E;} static <A,R,E extends Exception> R use(Supplier<A> a,Work<A,R,E> f) throws E{return f.call(a.get());} static String read(String s) throws IOException{return s;} static Integer read(Integer x) throws EOFException{return x;} String f() throws IOException{return use(()->"s",Test::read);}}',
        [],
    ),
    (
        "throws-constraint-inexact-reference-uses-the-selected-checked-exception",
        'import java.io.*; import java.util.function.*; class Test {interface Work<A,R,E extends Exception>{R call(A a) throws E;} static <A,R,E extends Exception> R use(Supplier<A> a,Work<A,R,E> f) throws E{return f.call(a.get());} static String read(String s) throws IOException{return s;} static Integer read(Integer x) throws EOFException{return x;} String f() throws EOFException{return use(()->"s",Test::read);}}',
        ["unhandled checked exception", "java.io.IOException"],
    ),
    (
        "throws-constraint-infers-the-resource-close-exception",
        'import java.io.*; class Test {static class Resource implements AutoCloseable {public void close() throws IOException {}} interface Action<E extends Exception>{void run() throws E;} static <E extends Exception> void use(Action<E> a) throws E{a.run();} void f() throws IOException{use(()->{try(Resource r=new Resource()){}});}}',
        [],
    ),
    (
        "throws-constraint-suppresses-a-try-exception-when-finally-cannot-complete",
        'import java.io.*; class Test {interface Action<E extends Exception>{void run() throws E;} static <E extends Exception> void use(Action<E> a) throws E{a.run();} void f(){use(()->{try{throw new IOException();}finally{throw new IllegalStateException();}});}}',
        [],
    ),
    (
        "throws-constraint-rejects-an-exception-outside-the-type-bound",
        'import java.io.*; class Test {interface Action<E extends IOException>{void run() throws E;} static <E extends IOException> void use(Action<E> a) throws E{a.run();} void f() throws Exception{use(()->{throw new Exception();});}}',
        ["overload"],
    ),
    (
        "throws-constraint-does-not-use-the-return-target-to-pick-an-overload",
        'import java.io.*; class Test {interface Work<T,E extends Exception>{T run() throws E;} static <T,E extends Exception> T use(Work<T,E> w,String x) throws E{return w.run();} static Integer use(Work<Integer,RuntimeException> w,Object x){return w.run();} static String read() throws IOException{return "";} Integer f() throws IOException{return use(Test::read,"x");}}',
        ["cannot return"],
    ),
    (
        "throws-constraint-can-widen-a-variable-shared-with-the-lambda-result",
        'import java.io.*; class Test {interface Work<T,E extends Exception>{T run() throws E;} static <E extends Exception> E use(Work<E,E> w) throws E{return w.run();} void f(boolean b) throws IOException{use(()->{if(b) throw new IOException(); return new EOFException();});}}',
        [],
    ),
    (
        "throws-constraint-shared-variable-rejects-incompatible-enclosing-target",
        'import java.io.*; class Test {interface Work<T,E extends Exception>{T run() throws E;} static <E extends Exception> E use(Work<E,E> w) throws E{return w.run();} EOFException f(boolean b) throws IOException{return use(()->{if(b) throw new IOException(); return new EOFException();});}}',
        ["cannot return"],
    ),
    (
        "throws-constraint-can-supply-the-parameter-of-a-sibling-lambda",
        'import java.io.*; import java.util.function.*; class Test {interface Work<A,R,E extends Exception>{R run(A a) throws E;} static <A,R,E extends Exception> R use(Work<A,R,E> w,Consumer<E> sink,A a) throws E{return w.run(a);} static String read(String a) throws IOException{return a;} static int read(int a) throws EOFException{return a;} String f() throws IOException{return use(Test::read,e->e.getMessage(),"s");}}',
        [],
    ),
    (
        "deferred-order-resolves-cycle-in-source-order",
        'import java.util.function.*; class Test {static String pick(Object x){return "";} static Integer pick(Integer x){return 0;} static <A,B> B use(Function<A,B> first,Function<B,A> second){return null;} String f(){return use(x->pick(x),y->1);}}',
        [],
    ),
    (
        "deferred-order-reversing-cycle-changes-overloaded-result",
        'import java.util.function.*; class Test {static String pick(Object x){return "";} static Integer pick(Integer x){return 0;} static <A,B> B use(Function<B,A> first,Function<A,B> second){return null;} Integer f(){return use(y->1,x->pick(x));}}',
        [],
    ),
    (
        "deferred-order-rejects-the-result-of-the-unselected-overload",
        'import java.util.function.*; class Test {static String pick(Object x){return "";} static Integer pick(Integer x){return 0;} static <A,B> B use(Function<A,B> first,Function<B,A> second){return null;} Integer f(){return use(x->pick(x),y->1);}}',
        ["cannot return"],
    ),
    (
        "deferred-order-reduces-a-later-producer-before-an-earlier-consumer",
        'import java.util.function.*; class Test {static <A,B,C> C use(Function<B,C> consume,Function<A,B> produce,A a){return null;} int f(){return use(s->s.trim(),i->i.toString(),1).length();}}',
        [],
    ),
    (
        "deferred-capture-upper-bound-matches-explicit-lambda-parameter",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(T t){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(){return use(values("s"),(String s)->s.trim());}}',
        [],
    ),
    (
        "deferred-capture-rejects-a-wider-explicit-lambda-parameter",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(T t){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(){return use(values("s"),(CharSequence s)->s.toString());}}',
        ["no applicable overload"],
    ),
    (
        "deferred-capture-super-bound-keeps-object-parameter",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? super T> values(T t){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(){return use(values("s"),(Object s)->s.toString());}}',
        [],
    ),
    (
        "deferred-capture-super-bound-rejects-lower-bound-as-lambda-parameter",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? super T> values(T t){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(){return use(values("s"),(String s)->s.trim());}}',
        ["no applicable overload"],
    ),
    (
        "deferred-capture-super-bound-uses-lower-bounds-from-other-arguments",
        'import java.util.*; class Test {static <T> List<? super T> lower(T t){return null;} static <A> void use(List<A> a,A x){} void f(){use(lower(1),2.0);}}',
        [],
    ),
    (
        "deferred-capture-super-bound-respects-declared-inner-bound",
        'import java.util.*; class Test {static <T extends Number> List<? super T> lower(T t){return null;} static <A> void use(List<A> a,A x){} void f(){use(lower(1),2.0);}}',
        [],
    ),
    (
        "deferred-capture-cannot-project-a-local-variable",
        'import java.util.*; import java.util.function.*; class Test {static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(List<? extends String> a){return use(a,(String s)->s.trim());}}',
        ["no applicable overload"],
    ),
    (
        "deferred-capture-preserves-invariant-assignment",
        'import java.util.*; class Test {static <T> List<? extends T> values(T t){return null;} List<String> f(){return values("s");}}',
        ["cannot return"],
    ),
    (
        "deferred-capture-distinguishes-two-nested-invocations",
        'import java.util.*; class Test {static <T> List<? extends T> values(T t){return null;} static <A> void both(List<A> a,List<A> b){} void f(){both(values("a"),values("b"));}}',
        ["no applicable overload"],
    ),
    (
        "deferred-capture-resolves-an-unconstrained-source-at-the-lambda",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(){return use(values(),x->x.toString());}}',
        [],
    ),
    (
        "deferred-capture-retains-the-declared-wildcard-upper-bound",
        'import java.util.*; import java.util.function.*; class Test {static <T extends CharSequence> List<? extends T> values(){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} int f(){return use(values(),x->x.length());}}',
        [],
    ),
    (
        "deferred-capture-cannot-narrow-an-unconstrained-wildcard",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(){return use(values(),(String s)->s.trim());}}',
        ["no applicable overload"],
    ),
    (
        "deferred-capture-conditional-arms-agree-on-explicit-lambda-parameter",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(T t){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(boolean b){return use(b?values("s"):values("t"),(String s)->s.trim());}}',
        [],
    ),
    (
        "deferred-capture-conditional-arm-with-different-bound-is-rejected",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(T t){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(boolean b){return use(b?values("s"):values(1),(String s)->s.trim());}}',
        ["no applicable overload"],
    ),
    (
        "deferred-capture-can-be-the-receiver-of-an-exact-method-reference",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(T t){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} int f(){return use(values("s"),String::trim).length();}}',
        [],
    ),
    (
        "deferred-capture-lambda-parameter-can-widen-with-a-covariant-formal",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(T t){return null;} static <A,R> R use(List<? extends A> a,Function<A,R> f){return null;} int f(){return use(values("s"),(CharSequence s)->s.length());}}',
        [],
    ),
    (
        "symbolic-nested-return-retains-only-constrained-type-argument",
        'import java.util.function.*; class Test {static class Pair<A,B>{} static <A,B> Pair<A,B> left(A a){return null;} static <A,B> B use(Pair<A,B> x,Function<A,B> f){return null;} int f(){return use(left("s"),s->s.trim()).length();}}',
        [],
    ),
    (
        "symbolic-nested-bounds-do-not-leak-between-invocations",
        'class Test {static class Box<T>{} static <T> Box<T> box(T x){return null;} static <A,B> B use(Box<A> a,Box<B> b){return null;} int f(){return use(box(1),box("s")).length();}}',
        [],
    ),
    (
        "symbolic-lambda-return-invokes-generic-method-with-lambda-parameter",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <A,B> B use(A a,Function<A,B> f){return f.apply(a);} int f(){return use(id("s"),s->id(s)).length();}}',
        [],
    ),
    (
        "symbolic-target-types-lambda-parameter-before-probing-its-body",
        'import java.util.function.*; class Test {static <T> T use(Function<T,T> f){return null;} String f(){return use(s->s.trim());}}',
        [],
    ),
    (
        "symbolic-exact-reference-constrains-sibling-lambda-parameter",
        'import java.util.function.*; class Test {static <A,B,C> C use(Function<A,B> f,Function<B,C> g){return null;} int f(){return use(String::trim,s->s.substring(1)).length();}}',
        [],
    ),
    (
        "symbolic-explicit-lambda-parameter-joins-nested-invocation",
        'import java.util.function.*; class Test {static <T> T empty(){return null;} static <T,R> R use(T v,Function<T,R> f){return f.apply(v);} int f(){return use(empty(),(String s)->s.substring(1)).length();}}',
        [],
    ),
    (
        "symbolic-rejects-conflicting-explicit-lambda-parameter",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <T,R> R use(T x,Function<T,R> f){return f.apply(x);} String f(){return use(id(1),(String s)->s.trim());}}',
        ["no applicable overload"],
    ),
    (
        "symbolic-rejects-exact-reference-with-incompatible-nested-bound",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <T,R> R use(T x,Function<T,R> f){return f.apply(x);} String f(){return use(id(1),String::trim);}}',
        ["no applicable overload"],
    ),
    (
        "symbolic-inexact-reference-waits-for-argument-bound",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <A,B> B use(A a,Function<A,B> f){return f.apply(a);} int f(){return use(id(1),String::valueOf).length();}}',
        [],
    ),
    (
        "symbolic-lambda-result-is-a-method-reference",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <A,B> B use(A a,Supplier<Function<A,B>> f){return f.get().apply(a);} int f(){return use(id("s"),()->String::trim).length();}}',
        [],
    ),
    (
        "symbolic-dependent-declared-bound-feeds-reference-and-lambda",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <A,B extends A,C> C use(B b,Function<A,C> f){return f.apply(b);} int f(){return use(id("s"),a->a.substring(1)).length();}}',
        [],
    ),
    (
        "symbolic-nested-declared-upper-bound-constrains-lambda-input",
        'import java.util.function.*; class Test {static class Box<T>{} static <T extends CharSequence> Box<T> box(){return null;} static <A,B> B use(Box<A> box,Function<A,B> f){return null;} int f(){return use(box(),s->s.length());}}',
        [],
    ),
    (
        "symbolic-rejects-conflicting-nested-declared-upper-bound",
        'import java.util.function.*; class Test {static class Box<T>{} static <T extends CharSequence> Box<T> box(){return null;} static <A,B> B use(Box<A> box,Function<A,B> f){return null;} String f(){return use(box(),(Integer i)->i.toString());}}',
        ["no applicable overload"],
    ),
    (
        "symbolic-generic-method-reference-preserves-partial-result-bounds",
        'import java.util.function.*; class Test {static class Pair<A,B>{} static <A,B> Pair<A,B> left(A a){return null;} static <A,B> B use(Function<String,Pair<A,B>> f,Function<A,B> g){return null;} int f(){return use(Test::left,s->s.substring(1)).length();}}',
        [],
    ),
    (
        "symbolic-generic-method-reference-uses-enclosing-result-target",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<T> use(Supplier<List<T>> f){return f.get();} List<String> f(){return use(Collections::emptyList);}}',
        [],
    ),
    (
        "symbolic-nested-call-defers-lambda-to-proper-enclosing-target",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <A,B> B use(Function<A,B> f,A a){return f.apply(a);} String f(){return use(id(s->s.trim()),"s");}}',
        [],
    ),
    (
        "symbolic-nested-call-defers-exact-reference-to-proper-enclosing-target",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <A,B> B use(Function<A,B> f,A a){return f.apply(a);} String f(){return use(id(String::trim),"s");}}',
        [],
    ),
    (
        "symbolic-does-not-infer-an-enclosing-result-from-an-unbound-lambda",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <A,B> B use(Function<A,B> f,A a){return f.apply(a);} int f(){return use(id(s->s.trim()),"s").length();}}',
        ["no applicable overload"],
    ),
    (
        "symbolic-shared-generic-upper-bounds-infer-a-type-argument",
        'import java.util.function.*; class Test {interface View<T>{} interface Left<T> extends View<T>{} interface Right extends View<String>{} static int inspect(Right r){return 0;} static <A,B extends Left<A>> A use(ToIntFunction<B> f){return null;} int f(){return use(Test::inspect).length();}}',
        [],
    ),
    (
        "symbolic-method-reference-infers-functional-throws",
        'import java.io.*; class Test {interface Work<T,E extends Exception>{T call() throws E;} static String read() throws IOException{return "";} static <T,E extends Exception> T use(Work<T,E> f) throws E{return f.call();} String f() throws IOException{return use(Test::read);}}',
        [],
    ),
    (
        "symbolic-lambda-infers-functional-throws",
        'import java.io.*; class Test {interface Work<T,E extends Exception>{T call() throws E;} static String read() throws IOException{return "";} static <T,E extends Exception> T use(Work<T,E> f) throws E{return f.call();} String f() throws IOException{return use(()->read());}}',
        [],
    ),
    (
        "symbolic-functional-throws-must-still-be-handled",
        'import java.io.*; class Test {interface Work<T,E extends Exception>{T call() throws E;} static String read() throws IOException{return "";} static <T,E extends Exception> T use(Work<T,E> f) throws E{return f.call();} String f(){return use(Test::read);}}',
        ["unhandled checked exception", "java.io.IOException"],
    ),
    (
        "symbolic-resolves-forward-variable-bound-before-defaulting",
        'class Test {static <A extends B,B> A make(){return null;} int f(){return make().hashCode();}}',
        [],
    ),
    (
        "symbolic-retains-recursive-upper-bound-on-unconstrained-result",
        'class Test {static <A extends Comparable<A>> A make(){return null;} int f(){return make().compareTo(null);}}',
        [],
    ),
    (
        "symbolic-resolves-mutually-recursive-upper-bounds-together",
        'class Test {static <A extends Comparable<B>,B extends Comparable<A>> A make(){return null;} int f(){return make().compareTo(null);}}',
        [],
    ),
    (
        "symbolic-recursive-upper-bound-rejects-unrelated-member-argument",
        'class Test {static <A extends Comparable<A>> A make(){return null;} int f(){return make().compareTo(1);}}',
        ["no applicable overload", "compareTo"],
    ),
    (
        "wildcard-upper-bound-captures-lower-bound-for-method-call",
        "class Test { <V extends Comparable<? super V>> V max(V a,V b){return a.compareTo(b)>0?a:b;} }",
        [],
    ),
    (
        "wildcard-upper-bound-rejects-unrelated-method-argument",
        "class Test { <V extends Comparable<? super V>> int f(V a){return a.compareTo(1);} }",
        ["no applicable overload", "compareTo"],
    ),
    (
        "wildcard-upper-bound-captures-lower-bound-for-method-reference",
        "import java.util.function.ToIntFunction; class Test { <V extends Comparable<? super V>> ToIntFunction<V> f(V a){return a::compareTo;} }",
        [],
    ),
    (
        "symbolic-nested-wildcard-capture-supplies-lambda-parameter-bound",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(T v){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} int f(){return use(values("s"),s->s.trim()).length();}}',
        [],
    ),
    (
        "symbolic-nested-wildcard-capture-rejects-unrelated-lambda-parameter",
        'import java.util.*; import java.util.function.*; class Test {static <T> List<? extends T> values(T v){return null;} static <A,R> R use(List<A> a,Function<A,R> f){return null;} String f(){return use(values("s"),(Integer i)->i.toString());}}',
        ["no applicable overload"],
    ),
    (
        "poly-nested-call-merges-with-established-lower-bound",
        'class Test {static <T> T id(T x){return x;} static <T> T pick(T a,T b){return b;} int f(){return pick("x",id(new StringBuilder())).length();}}',
        [],
    ),
    (
        "poly-conditional-combines-nested-call-and-standalone-arm",
        'class Test {static <T> T id(T x){return x;} int f(boolean b){return id(b ? id("x") : new StringBuilder()).length();}}',
        [],
    ),
    (
        "poly-conditional-keeps-constrained-arm-alongside-default",
        'import java.util.*; class Test {static <T> T first(List<T> x){return x.get(0);} int f(boolean b){return first(b ? Collections.emptyList() : Collections.singletonList("s")).length();}}',
        [],
    ),
    (
        "poly-lambda-input-constrained-by-nested-call",
        'import java.util.function.*; class Test {static <T> T id(T x){return x;} static <T,R> R map(T x,Function<T,R> f){return f.apply(x);} int f(){return map(id("x"),s->s.trim()).length();}}',
        [],
    ),
    (
        "poly-nested-lower-bounds-conflict-with-invariant-target",
        'class Test {static <T> T id(T x){return x;} static <T> T pick(T a,T b){return b;} String f(){return pick("x",id(1));}}',
        ["cannot return"],
    ),
    (
        "diamond-infers-from-assignment-target",
        "import java.util.*; class Test {List<String> x = new ArrayList<>();}",
        [],
    ),
    (
        "diamond-infers-from-constructor-arguments",
        'class Test {static class Box<T>{Box(T x){} T get(){return null;}} int f(){return new Box<>("s").get().length();}}',
        [],
    ),
    (
        "diamond-invocation-target-types-nested-creation",
        "import java.util.*; class Test {void take(List<String> x){} void f(){take(new ArrayList<>());}}",
        [],
    ),
    (
        "diamond-infers-generic-constructor-and-class-parameters",
        'class Test {static class Box<T>{<U extends T> Box(U u){}} Box<CharSequence> b=new Box<>("s");}',
        [],
    ),
    (
        "diamond-rejects-incompatible-constructor-argument",
        "class Test {static class Box<T>{Box(T x){}} Box<String> b=new Box<>(1);}",
        ["cannot be converted"],
    ),
    (
        "diamond-requires-generic-class",
        "class Test {Object x=new Test<>();}",
        ["invalid type argument"],
    ),
    (
        "poly-conditional-lambda-arms-constrain-the-same-type",
        'import java.util.function.*; class Test {static <T> T choose(Supplier<T> x){return x.get();} int f(boolean b){return choose(b ? ()->"x" : ()->"y").length();}}',
        [],
    ),
    (
        "poly-lambda-result-and-value-contribute-lower-bounds",
        'import java.util.function.*; class Test {static <T> T choose(T x,Supplier<T> y){return y.get();} int f(){return choose("x",()->new StringBuilder()).length();}}',
        [],
    ),
    (
        "poly-conditional-lambda-rejects-incompatible-target",
        'import java.util.function.*; class Test {static <T> T choose(Supplier<T> x){return x.get();} Number f(boolean b){return choose(b ? ()->"x" : ()->1);}}',
        ["cannot return"],
    ),
    (
        "poly-inference-merges-standalone-call-with-other-argument",
        'class Test {static <T> T choose(T x,T y){return y;} StringBuilder make(){return new StringBuilder();} int f(){return choose("x",make()).length();}}',
        [],
    ),
    (
        "poly-inference-merges-block-lambda-return-expressions",
        'import java.util.function.*; class Test {static <T> T run(Supplier<T> s){return s.get();} int f(boolean b){return run(()->{if(b)return "x"; return new StringBuilder();}).length();}}',
        [],
    ),
    (
        "poly-inference-uses-contextual-lambda-parameter-for-call-chain",
        'import java.util.function.*; class Test {static <T,R> R map(T x,Function<T,R> f){return f.apply(x);} int g(){return map("x",s->s.trim().toUpperCase()).length();}}',
        [],
    ),
    (
        "poly-inference-merges-exact-method-reference-return",
        'import java.util.function.*; class Test {static <T,R> R map(T x,Function<T,R> f){return f.apply(x);} int g(){return map("x",String::trim).length();}}',
        [],
    ),
    (
        "poly-inference-rejects-incompatible-exact-method-reference-result",
        'import java.util.function.*; class Test {static <T,R> R map(T x,Function<T,R> f){return f.apply(x);} Integer g(){return map("x",String::trim);}}',
        ["cannot return"],
    ),
    (
        "diamond-infers-anonymous-interface-type",
        'import java.util.function.*; class Test {Supplier<String> s=new Supplier<>(){public String get(){return "";}};}',
        [],
        "9",
    ),
    (
        "diamond-anonymous-interface-rejects-wrong-return",
        'import java.util.function.*; class Test {Supplier<String> s=new Supplier<>(){public Integer get(){return 1;}};}',
        ["incompatible with"],
        "9",
    ),
    (
        "override-cannot-add-checked-exception",
        "class Base {void f(){}} class Test extends Base {void f() throws java.io.IOException{}}",
        ["checked exception", "is not permitted by inherited method"],
    ),
    (
        "override-can-narrow-checked-exception",
        "class Base {void f() throws java.io.IOException{}} class Test extends Base {void f() throws java.io.FileNotFoundException{}}",
        [],
    ),
    (
        "override-can-add-unchecked-exception",
        "class Base {void f(){}} class Test extends Base {void f() throws IllegalStateException, AssertionError{}}",
        [],
    ),
    (
        "override-rejects-widening-parameterized-throws",
        "interface A<E extends Exception>{void f() throws E;} class Test implements A<java.io.IOException>{public void f() throws Exception{}}",
        ["is not permitted by inherited method"],
    ),
    (
        "static-method-hiding-cannot-widen-throws",
        "class Base {static void f(){}} class Test extends Base {static void f() throws java.io.IOException{}}",
        ["is not permitted by inherited method"],
    ),
    (
        "capture-generic-helper-accepts-unbounded-wildcard",
        "import java.util.*; class Test {static <T> void swap(List<T> x){x.set(0,x.get(1));} void f(List<?> x){swap(x);} }",
        [],
    ),
    (
        "capture-generic-helper-accepts-deferred-wildcard-result",
        "import java.util.*; class Test {static <T> T first(List<T> x){return x.get(0);} List<? extends Number> numbers(){return null;} Number f(){return first(numbers());} }",
        [],
    ),
    (
        "capture-unbounded-get-uses-declared-upper-bound",
        "class Test {static class Box<T extends CharSequence>{T get(){return null;}} int f(Box<?> b){return b.get().length();}}",
        [],
    ),
    (
        "capture-super-wildcard-permits-lower-bound-and-null",
        "import java.util.*; class Test {void f(List<? super Integer> a){a.add(1);a.add(null);} }",
        [],
    ),
    (
        "capture-independent-expressions-have-distinct-types",
        "import java.util.*; class Test { void f(List<?> a){a.set(0,a.get(0));} }",
        ["no applicable overload"],
    ),
    (
        "capture-invariant-arguments-cannot-share-unrelated-captures",
        "import java.util.*; class Test { static <T> void same(List<T> a,List<T> b){} void f(List<?> a,List<?> b){same(a,b);} }",
        ["no applicable overload"],
    ),
    (
        "inference-joins-distinct-capture-upper-bounds",
        "import java.util.*; class Test {static <T> T pick(T x,T y){return x;} Number f(List<? extends Number> a,List<? extends Number> b){return pick(a.get(0),b.get(0));}}",
        [],
    ),
    (
        "inference-combines-contravariant-bound-with-argument",
        "import java.util.*; class Test {static <T> T put(List<? super T> out,T value){out.add(value);return value;} String f(List<Object> out){return put(out,\"hello\");} }",
        [],
    ),
    (
        "inference-rejects-incompatible-lower-and-upper-bounds",
        "import java.util.*; class Test {static <T> void put(List<? super T> out,T value){out.add(value);} void f(List<Integer> out){put(out,\"hello\");} }",
        ["no applicable overload"],
    ),
    (
        "inference-reduces-parameterized-dependent-bound",
        "import java.util.*; class Test {static <E,L extends List<E>> E first(L xs){return xs.get(0);} int f(List<String> xs){return first(xs).length();}}",
        [],
    ),
    (
        "inference-target-cannot-invent-intersection-of-unrelated-classes",
        "class Test {static <T extends Number> T f(){return null;} String g(){return f();}}",
        ["cannot return"],
    ),
    (
        "inference-target-respects-narrower-declared-upper-bound",
        "class Test {static <T extends Number> T f(){return null;} Object g(){return f();}}",
        [],
    ),
    (
        "inference-uses-parameterized-interface-after-boxing",
        "class Test {static <T> T f(Comparable<T> x){return null;} Integer g(){return f(1);}}",
        [],
    ),
    (
        "boxing-does-not-make-incompatible-interface-argument-applicable",
        "class Test {static void f(Comparable<Long> x){} void g(){f(1);}}",
        ["no applicable overload"],
    ),
    (
        "inference-defaults-unconstrained-throws-to-runtime-exception",
        "class Test {static <E extends Exception> void throwIt(Exception e) throws E {throw (E)e;} void f(){throwIt(new Exception());}}",
        [],
    ),
    (
        "inference-cannot-default-to-unchecked-outside-declared-throws-bound",
        "class Test {static <E extends java.io.IOException> void throwIt() throws E {} void f(){throwIt();}}",
        ["unhandled checked exception", "java.io.IOException"],
    ),
    (
        "resource-close-checked-exception",
        "class Test { static class R implements AutoCloseable {public void close() throws java.io.IOException{}} void f(){try(R r=new R()){} } }",
        ["unhandled checked exception", "java.io.IOException"],
    ),
    (
        "resource-close-checked-exception-caught",
        "class Test {static class R implements AutoCloseable {public void close() throws java.io.IOException{}} void f(){try(R r=new R()){}catch(java.io.IOException e){} }}",
        [],
    ),
    (
        "resource-close-uses-declared-type",
        "class Test {static class R implements AutoCloseable {public void close(){}} void f(){try(AutoCloseable r=new R()){} }}",
        ["unhandled checked exception", "java.lang.Exception"],
    ),
    (
        "resource-close-uses-narrower-override",
        "class Test {static class R implements java.io.Closeable {public void close(){}} void f(){try(R r=new R()){} }}",
        [],
    ),
    (
        "resource-close-substitutes-generic-exception",
        "class Test {static class R<E extends Exception> implements AutoCloseable {public void close() throws E{}} void f() throws java.io.IOException{try(R<java.io.IOException> r=new R<java.io.IOException>()){} }}",
        [],
    ),
    (
        "resource-close-intersects-inherited-exceptions",
        "class Test {interface A extends AutoCloseable {void close() throws java.io.IOException;} interface B extends AutoCloseable {void close() throws ReflectiveOperationException;} <T extends A&B> void f(T x){try(T resource=x){} }}",
        [],
    ),
    (
        "resource-must-be-closeable",
        "class Test {void f(){try(Object r=new Object()){} }}",
        ["does not implement java.lang.AutoCloseable"],
    ),
    (
        "anonymous-initializer-exception-propagates-to-creation",
        "class Test {static int read() throws java.io.IOException{return 0;} void f(){new Object(){int value=read();};}}",
        ["unhandled checked exception", "java.io.IOException"],
    ),
    (
        "anonymous-initializer-exception-is-caught-around-creation",
        "class Test {static int read() throws java.io.IOException{return 0;} void f(){try{new Object(){int value=read();};}catch(java.io.IOException e){}}}",
        [],
    ),
    (
        "declared-resource-is-final",
        "class Test {static class R implements AutoCloseable {public void close(){}} void f(){try(R r=new R()){r=new R();} }}",
        ["cannot assign a value to final variable 'r'"],
    ),
    (
        "precise-rethrow-retains-narrower-checked-exception",
        "class Test {void f() throws java.io.IOException {try{throw new java.io.IOException();}catch(Exception e){throw e;}}}",
        [],
    ),
    (
        "precise-rethrow-must-be-handled",
        "class Test {void f(){try{throw new java.io.IOException();}catch(Exception e){throw e;}}}",
        ["unhandled checked exception", "java.io.IOException"],
    ),
    (
        "rethrow-retains-narrowing-after-earlier-handler",
        "class Test {void g() throws java.io.IOException, ReflectiveOperationException{} void f() throws ReflectiveOperationException {try{g();}catch(java.io.IOException e){}catch(Exception e){throw e;}}}",
        [],
    ),
    (
        "rethrow-of-reassigned-catch-parameter-uses-declared-type",
        "class Test {void f(boolean b) throws java.io.IOException {try{throw new java.io.IOException();}catch(Exception e){if(b)throw e; e=new Exception();}}}",
        ["unhandled checked exception", "java.lang.Exception"],
    ),
    (
        "checked-catch-with-no-matching-exception",
        "class Test {void f(){try{}catch(java.io.IOException e){}}}",
        ["is never thrown"],
    ),
    (
        "checked-catch-shadowed-by-earlier-handler",
        "class Test {void f(){try{throw new java.io.IOException();}catch(Exception e){}catch(java.io.IOException e){}}}",
        ["has already been caught"],
    ),
    (
        "precise-multicatch-rethrow-retains-both-alternatives",
        "class Test {void g() throws java.io.IOException, ReflectiveOperationException{} void f() throws java.io.IOException, ReflectiveOperationException{try{g();}catch(java.io.IOException|ReflectiveOperationException e){throw e;}}}",
        [],
    ),
    (
        "multicatch-alternatives-cannot-be-related",
        "class Test {void f(){try{throw new java.io.IOException();}catch(Exception|java.io.IOException e){}}}",
        ["cannot be subtypes of one another"],
    ),
    (
        "catch-type-must-be-throwable",
        "class Test {void f(){try{}catch(Object e){}}}",
        ["is not a subtype of java.lang.Throwable"],
    ),
    (
        "constant-false-while-body-unreachable",
        "class Test {static final boolean RUN=1>2; void f(){while(RUN){}}}",
        ["unreachable statement"],
    ),
    (
        "constant-false-basic-for-body-unreachable",
        "class Test {final int x; Test(){for(x=1;false;){} }}",
        ["unreachable statement"],
    ),
    (
        "infinite-loop-does-not-require-return",
        "class Test {int f(){for(;;){}}}",
        [],
    ),
    (
        "nested-break-does-not-exit-infinite-loop",
        "class Test {void f(){while(true){switch(1){default:break;}} int n=0;}}",
        ["unreachable statement"],
    ),
    (
        "reachable-break-exits-constant-true-loop",
        "class Test {int f(){while(true){if(false)break;} return 1;}}",
        [],
    ),
    (
        "finally-break-overrides-infinite-loop",
        "class Test {int f(){while(true){try{continue;}finally{break;}} return 1;}}",
        [],
    ),
    (
        "labeled-continue-can-complete-do-while",
        "class Test {int f(){outer:do{continue outer;}while(false); return 1;}}",
        [],
    ),
    (
        "noncompleting-finally-suppresses-checked-exception",
        "class Test {void f(){try{throw new java.io.IOException();}finally{while(true){}}}}",
        [],
    ),
    (
        "switch-default-return-completes-method-abruptly",
        "class Test {int f(int n){switch(n){case 0:return 0;default:return 1;}}}",
        [],
    ),
    (
        "switch-break-makes-later-statement-reachable",
        "class Test {int f(int n){switch(n){default:break;} return 1;}}",
        [],
    ),
    (
        "statement-after-switch-break-within-group-is-unreachable",
        "class Test {void f(int n){switch(n){default:break; int x=0;}}}",
        ["unreachable statement"],
    ),
    (
        "written-type-argument-outside-declared-bound",
        "class Test { static class Box<T extends Number>{} Box<String> x; }",
        ["does not satisfy bound"],
    ),
    (
        "written-type-argument-satisfies-dependent-bound",
        "class Test { static class Box<A extends Number, B extends A>{} Box<Number,Integer> x; }",
        [],
    ),
    (
        "written-type-argument-violates-dependent-bound",
        "class Test { static class Box<A extends Number, B extends A>{} Box<Integer,Double> x; }",
        ["does not satisfy bound"],
    ),
    (
        "written-type-argument-satisfies-recursive-enum-bound",
        "class Test { enum E {ONE} static class Box<T extends Enum<T>>{} Box<E> x; }",
        [],
    ),
    (
        "written-type-argument-violates-external-bound",
        "class Test { java.lang.Enum<String> x; }",
        ["does not satisfy bound"],
    ),
    (
        "checked-exception-must-be-caught-or-declared",
        "class Test { void f(){throw new java.io.IOException();} }",
        ["unhandled checked exception"],
    ),
    (
        "checked-exception-invocation-must-be-caught-or-declared",
        "class Test { static void g() throws java.io.IOException {} void f(){g();} }",
        ["unhandled checked exception"],
    ),
    (
        "checked-exception-is-covered-by-catch",
        "class Test { void f(){try {throw new java.io.IOException();}catch(Exception e){}} }",
        [],
    ),
    (
        "checked-exception-is-covered-by-throws",
        "class Test { void f() throws Exception {throw new java.io.IOException();} }",
        [],
    ),
    (
        "checked-exception-is-suppressed-by-abrupt-finally",
        "class Test { void f(){try{throw new java.io.IOException();}finally{return;}} }",
        [],
    ),
    (
        "checked-exception-inside-lambda-needs-compatible-target",
        "class Test { Runnable f(){return ()->{throw new java.io.IOException();};} }",
        ["unhandled checked exception"],
    ),
    (
        "checked-exception-inside-lambda-declared-by-target",
        "class Test { java.util.concurrent.Callable<Integer> f(){return ()->{throw new java.io.IOException();};} }",
        [],
    ),
    (
        "inner-construction-uses-qualified-enclosing-instance",
        "class Outer {class Inner {}} class Test {Outer.Inner f(Outer x){return x.new Inner();}}",
        [],
    ),
    (
        "inner-construction-uses-lexical-enclosing-instance",
        "class Test {class Inner {} Inner f(){return new Inner();}}",
        [],
    ),
    (
        "inner-construction-needs-enclosing-instance",
        "class Outer {class Inner {}} class Test {Outer.Inner f(){return new Outer.Inner();}}",
        ["an enclosing instance of"],
    ),
    (
        "static-nested-class-rejects-value-qualifier",
        "class Outer {static class Nested {}} class Test {Outer.Nested f(Outer x){return x.new Nested();}}",
        ["cannot be instantiated with an enclosing instance"],
    ),
    (
        "inner-constructor-reference-needs-enclosing-instance",
        "class Outer {class Inner {}} class Test {java.util.function.Supplier<Outer.Inner> f=Outer.Inner::new;}",
        ["an enclosing instance of"],
    ),
    (
        "inner-constructor-reference-uses-lexical-instance",
        "class Test {class Inner {} java.util.function.Supplier<Inner> f=Inner::new;}",
        [],
    ),
    (
        "override-can-widen-access",
        "class Base {protected Number n(){return 1;}} class Test extends Base {public Integer n(){return 2;}}",
        [],
    ),
    (
        "override-cannot-reduce-access",
        "class Base {public Number n(){return 1;}} class Test extends Base {protected Integer n(){return 2;}}",
        ["cannot reduce the visibility"],
    ),
    (
        "override-respects-inherited-final-method",
        "class Base {final int n(){return 1;}} class Test extends Base {int n(){return 2;}}",
        ["cannot override or hide final method"],
    ),
    (
        "override-rejects-instance-static-mismatch",
        "class Base {int n(){return 1;}} class Test extends Base {static int n(){return 2;}}",
        ["disagree on static modifiers"],
    ),
    (
        "override-rejects-incompatible-reference-return",
        'interface A {String f();} class Test implements A {public Object f(){return "";}}',
        ["incompatible with", "inherited method"],
    ),
    (
        "override-rejects-widening-primitive-return",
        "class Base {long n(){return 1;}} class Test extends Base {int n(){return 2;}}",
        ["incompatible with", "inherited method"],
    ),
    (
        "override-substitutes-generic-return-type",
        'interface A<T> {T f();} class Test implements A<CharSequence> {public String f(){return "";}}',
        [],
    ),
    (
        "inherits-conflicting-default-methods",
        "interface A{default int f(){return 1;}} interface B{default int f(){return 2;}} class Test implements A,B {}",
        ["inherits conflicting methods"],
    ),
    (
        "explicit-override-resolves-default-method-conflict",
        "interface A{default int f(){return 1;}} interface B{default int f(){return 2;}} class Test implements A,B {public int f(){return 3;}}",
        [],
    ),
    (
        "interface-super-preserves-generic-arguments-for-lambda",
        'import java.util.function.Function; interface A<T>{default <R> R f(Function<T,R> fn){return fn.apply(null);}} class Test implements A<String>{String g(){return A.super.f(x->x.trim());}}',
        [],
    ),
    (
        "qualified-interface-super-method-reference",
        'import java.util.function.Supplier; class Outer{interface A{default String f(){return "";}}} class Test implements Outer.A{Supplier<String> g(){return Outer.A.super::f;}}',
        [],
    ),
    (
        "interface-super-cannot-select-redundant-superinterface",
        "interface A{default int f(){return 1;}} interface B extends A{} class Test implements A,B{int g(){return A.super.f();}}",
        ["not a valid qualifier"],
    ),
    (
        "interface-super-cannot-call-abstract-method",
        "interface A{void f();} abstract class Test implements A{void g(){A.super.f();}}",
        ["cannot be called through super"],
    ),
    (
        "interface-super-cannot-bypass-override-in-other-direct-interface",
        "interface A{default int f(){return 1;}} interface B extends A{} interface C extends A{default int f(){return 2;}} class Test implements B,C{int g(){return B.super.f();}}",
        ["cannot be called through super"],
    ),
    (
        "abstract-class-may-leave-inherited-method-unimplemented",
        "interface A {int n();} abstract class Test implements A {}",
        [],
    ),
    (
        "anonymous-class-must-implement-abstract-method",
        "class Test {Runnable f(){return new Runnable(){};}}",
        ["does not implement abstract method"],
    ),
    (
        "anonymous-class-implements-abstract-method",
        "class Test {Runnable f(){return new Runnable(){public void run(){}};}}",
        [],
    ),
    (
        "local-class-uses-assigned-local-and-members",
        "class Test { int f(int a){ int x=a; class Local { int read(){return x;} } return new Local().read(); } }",
        [],
    ),
    (
        "local-class-cannot-read-unassigned-capture",
        "class Test { void f(){ int x; class Local { int read(){return x;} } x=1; } }",
        ["might not have been initialized"],
    ),
    (
        "local-class-rejects-reassigned-capture",
        "class Test { void f(){ int x=1; class Local { int read(){return x;} } x=2; } }",
        ["referenced from an inner class must be final or effectively final"],
    ),
    (
        "local-class-cannot-escape-its-block",
        "class Test { void f(){ {class Local {}} new Local(); } }",
        ["cannot resolve 'Local'"],
    ),
    (
        "local-class-blank-final-assigned-by-constructor",
        "class Test { int f(){class Local { final int x; Local(){x=1;} } return new Local().x; } }",
        [],
    ),
    (
        "anonymous-class-blank-final-assigned-by-initializer",
        "class Test { int f(){return new Object(){final int x; {x=1;} }.x;} }",
        [],
    ),
    (
        "anonymous-class-blank-final-missing-assignment",
        "class Test { void f(){new Object(){final int x;};} }",
        ["might not have been initialized"],
    ),
    (
        "anonymous-class-inaccessible-base-member",
        "class Base {private int x;} class Test { int f(){return new Base(){int read(){return this.x;} }.read();} }",
        ["cannot resolve 'x'"],
    ),
    (
        "anonymous-class-rejects-final-base",
        "class Test { void f(){new String(){};} }",
        ["cannot be instantiated here"],
    ),
    (
        "conditional-argument-target-types-both-generic-calls",
        "import java.util.*; class Test { void take(List<String> x){} void f(boolean b){take(b ? Collections.emptyList() : Collections.emptyList());} }",
        [],
    ),
    (
        "conditional-argument-supertype-target-and-null",
        "import java.util.*; class Test { void take(Collection<? extends CharSequence> x){} void f(boolean b){take(b ? Collections.emptyList() : null);} }",
        [],
    ),
    (
        "conditional-target-in-return-and-assignment",
        'import java.util.*; class Test { List<String> f(boolean b){List<String> x; x=(b ? Collections.emptyList() : Collections.singletonList("x")); return b ? x : Collections.emptyList();} }',
        [],
    ),
    (
        "conditional-generic-argument-infers-common-interface",
        'class Test {static <T> T id(T x){return x;} int f(boolean b){return id(b ? "x" : new StringBuilder()).length();}}',
        [],
    ),
    (
        "conditional-target-in-varargs-and-nested-branches",
        "import java.util.*; class Test { final void take(int n,List<String>... x){} void f(boolean b){take(1,b ? (b ? Collections.emptyList() : null) : Collections.emptyList());} }",
        [],
    ),
    (
        "conditional-target-wrong-generic-arm",
        'import java.util.*; class Test { void take(List<String> x){} void f(boolean b){take(b ? Collections.singletonList(1) : Collections.singletonList("x"));} }',
        ["no applicable overload of 'take'"],
    ),
    (
        "conditional-target-ambiguous-overload",
        "class Test { static <T> T value(){return null;} void take(String x){} void take(Integer x){} void f(boolean b){take(b ? value() : value());} }",
        ["ambiguous call"],
    ),
    (
        "conditional-target-lambda-arms",
        'import java.util.function.*; class Test { void take(Supplier<String> x){} void f(boolean b){take(b ? ()->"x" : ()->"y");} }',
        [],
    ),
    (
        "conditional-target-lambda-arm-incompatible",
        'import java.util.function.*; class Test { void take(Supplier<String> x){} void f(boolean b){take(b ? ()->"x" : ()->1);} }',
        ["no applicable overload of 'take'"],
    ),
    (
        "conditional-target-invalid-selector",
        "import java.util.*; class Test { void take(List<String> x){} void f(){take(1 ? Collections.emptyList() : Collections.emptyList());} }",
        ["condition must have type boolean"],
    ),
    (
        "numeric-conditional-promoted-for-overload",
        'class Test { int take(long x){return 1;} String take(int x){return "";} int f(boolean b){return take(b ? 1 : 2L);} }',
        [],
    ),
    (
        "numeric-conditional-narrows-representable-constant",
        'class Test { int take(byte x){return 1;} String take(int x){return "";} int f(boolean b){return take(b ? (byte)1 : 2);} }',
        [],
    ),
    (
        "array-length-remains-readable",
        "class Test { int[] values; int f(){return values.length;} }",
        [],
    ),
    (
        "ordinary-length-field-remains-writable",
        "class Test { int length; void f(Test x){x.length=2;} }",
        [],
    ),
    (
        "missing-non-array-length-member",
        "class Test { int f(Object x){return x.length;} }",
        ["cannot resolve 'length'"],
    ),
    (
        "inaccessible-non-array-length-member",
        "class Box {private int length;} class Test { int f(Box x){return x.length;} }",
        ["not accessible"],
    ),
    (
        "array-length-assignment",
        "class Test { void f(int[] x){x.length=1;} }",
        ["final variable 'length'"],
    ),
    (
        "array-length-increment",
        "class Test { void f(int[] x){x.length++;} }",
        ["final variable 'length'"],
    ),
    (
        "array-clone-has-covariant-result",
        "class Test { int[] f(int[] x){return x.clone();} }",
        [],
    ),
    (
        "array-clone-bound-reference",
        "import java.util.function.*; class Test { Supplier<int[]> f(int[] x){return x::clone;} }",
        [],
    ),
    (
        "array-clone-unbound-reference",
        "import java.util.function.*; class Test { UnaryOperator<int[]> f(){return int[]::clone;} }",
        [],
    ),
    (
        "array-clone-reference-wrong-return-type",
        "import java.util.function.*; class Test { Supplier<long[]> f(int[] x){return x::clone;} }",
        ["does not match functional interface"],
    ),
    (
        "array-receiver-inherits-public-object-methods",
        "class Test { int f(int[] x){return x.hashCode();} }",
        [],
    ),
    (
        "object-receiver-clone-remains-protected",
        "class Test { Object f(Object x) throws CloneNotSupportedException {return x.clone();} }",
        ["not accessible"],
    ),
    (
        "static-interface-method-rejects-value-qualifier",
        "interface I { static int n(){return 1;} } class Test { int f(I i){return i.n();} }",
        ["static interface method 'n' must be qualified by its declaring interface"],
    ),
    (
        "static-interface-method-accepts-its-interface",
        "interface I { static int n(){return 1;} } class Test { int f(){return I.n();} }",
        [],
    ),
    (
        "static-class-method-accepts-value-qualifier",
        "class Test { static int n(){return 1;} int f(Test t){return t.n();} }",
        [],
    ),
    (
        "lambda-cannot-assign-enclosing-blank-final-local",
        "class Test { void f(){final int x; Runnable r=()->{x=1;}; x=2;} }",
        ["final variable 'x'"],
    ),
    (
        "lambda-can-assign-its-own-blank-final-local",
        "class Test { Runnable f(){return ()->{final int x; x=1; System.out.println(x);};} }",
        [],
    ),
    (
        "blank-final-local-reassigned-after-constant-false-arm",
        "class Test { void f(){final int x; if(false)x=1; x=2;} }",
        ["might already have been assigned"],
    ),
    (
        "blank-final-field-reassigned-in-finally-after-false-arm",
        "class Test { final int x; Test(){try{if(false)x=1;}finally{x=2;}} }",
        ["might already have been assigned"],
    ),
    (
        "blank-final-field-reassigned-in-finally-after-short-circuit",
        "class Test { final int x; Test(){try{if(false && (x=1)==1){}}finally{x=2;}} }",
        ["might already have been assigned"],
    ),
    (
        "blank-final-field-catch-after-inactive-write",
        "class Test { final int x; Test(){try{if(false)x=1;throw new RuntimeException();}catch(RuntimeException e){x=2;}} }",
        [],
    ),
    (
        "uninitialized-local-read-in-constant-false-arm",
        "class Test { void f(){int x; if(false)System.out.println(x);} }",
        [],
    ),
    (
        "nested-generic-target-type",
        "import java.util.*; class Test { void take(List<String> x){} void f(){take(Collections.emptyList());} }",
        [],
    ),
    (
        "nested-generic-target-through-generic-method",
        "import java.util.*; class Test { static <T> T id(T x){return x;} List<String> f(){return id((Collections.emptyList()));} }",
        [],
    ),
    (
        "nested-generic-inference-prefers-constrained-argument",
        'import java.util.*; class Test { static <T> List<T> pick(List<T> a,List<T> b){return a;} void f(){pick(Collections.emptyList(),Collections.singletonList("x"));} }',
        [],
    ),
    (
        "nested-generic-inference-combines-lower-bounds",
        "import java.util.*; class Test { static <T> void pick(List<T> a,List<T> b){} void f(){pick(Collections.singletonList(1),Collections.singletonList(2L));} }",
        [],
    ),
    (
        "nested-generic-inference-rejects-conflicting-invariant-arguments",
        'import java.util.*; class Test { static <T> void pick(List<T> a,List<T> b){} static <T> List<T> exact(List<T> x){return x;} void f(List<String> a,List<Integer> b){pick(exact(a),exact(b));} }',
        ["no applicable overload"],
    ),
    (
        "nested-generic-supertype-target",
        "import java.util.*; class Test { void take(Collection<String> x){} void f(){take(Collections.emptyList());} }",
        [],
    ),
    (
        "nested-generic-bounded-supertype-target",
        "import java.util.*; class Test { void take(Collection<? extends CharSequence> x){} void f(){take(Collections.emptyList());} }",
        [],
    ),
    (
        "nested-generic-varargs-target",
        "import java.util.*; class Test { final void take(int a,List<String>... xs){} void f(){take(1,Collections.emptyList(),Collections.emptyList());} }",
        [],
    ),
    (
        "nested-generic-target-keeps-argument-constraints",
        "import java.util.*; class Test { void take(List<String> x){} void f(){take(Collections.singletonList(1));} }",
        ["no applicable overload"],
    ),
    (
        "nested-generic-target-widens-lower-bound",
        "import java.util.*; class Test { void take(List<Number> x){} void f(){take(Collections.singletonList(1));} }",
        [],
    ),
    (
        "nested-generic-target-ambiguous",
        "class Test { static <T> T value(){return null;} void take(String x){} void take(Integer x){} void f(){take(value());} }",
        ["ambiguous call"],
    ),
    (
        "missing-method-in-nested-invocation",
        "class Test { void take(String s){} void f(){take(missing());} }",
        ["no applicable overload of 'missing'"],
    ),
    (
        "private-intermediate-field-receiver",
        "class Box { private String text; } class Test { int f(Box b){return b.text.length();} }",
        ["not accessible"],
    ),
    (
        "public-intermediate-field-receiver",
        "class Box { public String text; } class Test { int f(Box b){return b.text.length();} }",
        [],
    ),
    (
        "qualified-this-enclosing-instance",
        "class Test { class Nested { Test f(){return Test.this;} } }",
        [],
    ),
    (
        "qualified-this-static-nested-class",
        "class Test { static class Nested { Test f(){return Test.this;} } }",
        ["non-static member 'this'"],
    ),
    (
        "qualified-this-unrelated-class",
        "class Other {} class Test { Other f(){return Other.this;} }",
        ["cannot resolve 'Other'"],
    ),
    (
        "enclosing-this-in-constructor-arguments",
        "class Test { class Inner { Inner(){this(Test.this);} Inner(Test t){} } }",
        [],
    ),
    (
        "enclosing-members-in-constructor-arguments",
        "class Test { int x=1; int n(){return 2;} class Inner { Inner(){this(x+n());} Inner(int i){} } }",
        [],
    ),
    (
        "current-this-in-constructor-arguments",
        "class Test { Test(){this(Test.this);} Test(Test t){} }",
        ["non-static member 'this'"],
    ),
    (
        "static-field-declared-after-constructor",
        "class Test { Test(){this(n);} Test(int i){} static int n; }",
        [],
    ),
    (
        "simple-forward-assignment-in-field-initializer",
        "class Test { int a=(x=1); int x; }",
        [],
    ),
    (
        "compound-forward-assignment-in-field-initializer",
        "class Test { int a=(x+=1); int x; }",
        ["illegal forward reference"],
    ),
    (
        "forward-read-in-instance-initializer",
        "class Test { { int y=x; } int x; }",
        ["illegal forward reference"],
    ),
    (
        "forward-read-in-static-initializer",
        "class Test { static { int y=x; } static int x; }",
        ["illegal forward reference"],
    ),
    (
        "forward-read-in-field-initializer-lambda",
        "class Test { java.util.function.IntSupplier f=()->x; int x; }",
        ["illegal forward reference"],
    ),
    (
        "blank-field-read-as-call-receiver",
        'class Test { final String text; Test(){this.text.length(); text="";} }',
        ["might not have been initialized"],
    ),
    (
        "blank-field-parenthesized-this-read",
        'class Test { final String text; Test(){(this).text.length(); text="";} }',
        ["might not have been initialized"],
    ),
    (
        "blank-field-parenthesized-this-write",
        "class Test { final int x; Test(){(this).x=1;} }",
        [],
    ),
    (
        "blank-field-qualified-this-read",
        'class Test { final String text; Test(){Test.this.text.length(); text="";} }',
        [],
    ),
    (
        "blank-field-write-in-while-condition",
        "class Test { final int x; Test(int n){while((x=n)>0){n--;} } }",
        ["might already have been assigned"],
    ),
    (
        "blank-field-write-in-do-while-condition",
        "class Test { final int x; Test(int n){do{n--;}while((x=n)>0);} }",
        ["might already have been assigned"],
    ),
    (
        "blank-field-write-in-for-condition",
        "class Test { final int x; Test(int n){for(;(x=n)>0;n--){} } }",
        ["might already have been assigned"],
    ),
    (
        "blank-field-write-in-nonrepeating-loop-condition",
        "class Test { final int x; Test(int n){while((x=n)>0){break;} } }",
        [],
    ),
    (
        "implicit-super-no-applicable-constructor",
        "class Parent { Parent(int n){} } class Test extends Parent {}",
        ["no applicable overload"],
    ),
    (
        "implicit-super-inaccessible-constructor",
        "class Parent { private Parent(){} } class Test extends Parent { Test(){} }",
        ["not accessible"],
    ),
    (
        "implicit-super-varargs-constructor",
        "class Parent { Parent(int... n){} } class Test extends Parent { Test(){} }",
        [],
    ),
    (
        "constructor-delegation-before-this",
        "class Test { int x=2; Test(){this(x);} Test(int n){} }",
        ["non-static member 'x'"],
    ),
    (
        "constructor-delegation-static-and-parameter",
        "class Test { static int x=2; Test(int n){this(n+x, 1);} Test(int n,int m){} }",
        [],
    ),
    (
        "inferred-intersection-from-common-interfaces",
        "class Test { interface A{int a();} interface B{int b();} static class X implements A,B { public int a(){return 1;} public int b(){return 2;} } static class Y extends X {} static class Z implements A,B { public int a(){return 3;} public int b(){return 4;} } static <T extends A&B> T choose(T a,T b){return a;} int f(){return choose(new Y(),new Z()).b();} }",
        [],
    ),
    (
        "inferred-intersection-missing-bound",
        "class Test { interface A{} interface B{} static class X implements A,B {} static class Y implements A {} static <T extends A&B> T choose(T a,T b){return a;} Object f(){return choose(new X(),new Y());} }",
        ["no applicable overload"],
    ),
    (
        "inferred-intersection-preserves-class-bound",
        "class Test { interface A{} interface B{} static class Base {} static class X extends Base implements A,B {} static class Y extends Base implements A,B {} static class Z extends Base implements A {} static <T extends Base&A> T choose(T a,T b,T c){return a;} Base f(){return choose(new X(),new Y(),new Z());} }",
        [],
    ),
    (
        "intersection-final-class",
        "class Test { Object f(Object o){ return (String & Runnable)o; } }",
        [],
    ),
    (
        "intersection-class-in-interface-position",
        "class Test { Object f(Object o){ return (Runnable & String)o; } }",
        ["invalid or repeated interface bound"],
    ),
    (
        "blank-field-both-branches",
        "class Test { final int x; Test(boolean b){ if(b)this.x=1; else x=2; } }",
        [],
    ),
    (
        "blank-field-missing-branch",
        "class Test { final int x; Test(boolean b){if(b)this.x=1;} }",
        ["might not have been initialized"],
    ),
    (
        "blank-field-read",
        "class Test { final int x; Test(){int k=this.x; x=k;} }",
        ["might not have been initialized"],
    ),
    (
        "blank-field-reassigned",
        "class Test { final int x; Test(){ x=1; this.x=2;} }",
        ["might already have been assigned"],
    ),
    (
        "blank-field-delegation",
        "class Test { final int x; Test(){ this(1); } Test(int v){this.x=v;} }",
        [],
    ),
    (
        "blank-field-delegation-reassignment",
        "class Test { final int x; Test(){ this(1); x=2;} Test(int v){x=v;} }",
        ["might already have been assigned"],
    ),
    (
        "blank-field-normal-return",
        "class Test { final int x; Test(boolean b){if(b)return; x=2;} }",
        ["might not have been initialized"],
    ),
    (
        "blank-field-abrupt-exit",
        "class Test { final int x; Test(){throw new RuntimeException();} }",
        [],
    ),
    (
        "blank-field-finally-return",
        "class Test { final int x; Test(){try{return;}finally{x=2;}} }",
        [],
    ),
    (
        "static-blank-field",
        "class Test { static final int x; static {x=1;} }",
        [],
    ),
    (
        "blank-field-instance-initializer",
        "class Test { final int x; {this.x=2;} }",
        [],
    ),
    (
        "blank-field-default-constructor",
        "class Test { final int x; }",
        ["might not have been initialized"],
    ),
    (
        "blank-field-assignment-outside-constructor",
        "class Test { final int x; Test(){x=1;} void f(){x=2;} }",
        ["cannot assign"],
    ),
    (
        "blank-field-other-receiver",
        "class Test { final int x; Test(Test that){x=1;that.x=2;} }",
        ["cannot assign"],
    ),
    (
        "recursive-constructor",
        "class Test { Test(){this(1);} Test(int x){this();} }",
        ["recursive constructor"],
    ),
    (
        "intersection-cast-members",
        "class Test { interface A{int a();} interface B{int b();} int f(Object o){return ((A&B)o).b();} }",
        [],
    ),
    (
        "intersection-lambda",
        "class Test { Object f(){return (Runnable & java.io.Serializable) () -> {}; } }",
        [],
    ),
    (
        "intersection-repeated",
        "class Test { Object f(Object o){return (Runnable & Runnable)o;} }",
        ["invalid or repeated interface bound"],
    ),
    (
        "intersection-conversion",
        "class Test { interface A{} interface B{} B f(Object o){return (A&B)o;} }",
        [],
    ),
    (
        "bounded-member-call",
        "class Test { interface A{int a();} interface B{int b();} <T extends A&B> int f(T t){return t.a()+t.b();} }",
        [],
    ),
    (
        "bounded-type-variable-conversion",
        "class Test { <T extends Number> Number f(T t){return t;} }",
        [],
    ),
    (
        "dependent-generic-bounds",
        "class Test { static <T,U extends T> T f(U u){return u;} String g(){return f(\"x\");} }",
        [],
    ),
    (
        "common-generic-bound",
        "class Test { static <T extends Number> T f(T a,T b){return a;} Number g(){return f(1,2L);} }",
        [],
    ),
    (
        "generic-arguments-invariant",
        "import java.util.*; class Test { static <T> void f(List<T> a,List<T> b){} void g(List<String> a,List<Integer> b){f(a,b);} }",
        ["no applicable overload"],
    ),
    (
        "generic-null-argument",
        "class Test { static <T> T f(T t){return t;} void g(){f(null);} }",
        [],
    ),
    (
        "assert-false-path",
        "class Test { void f(boolean b){ int x; assert b || (x=1)==0 : x; } }",
        [],
    ),
    (
        "assert-maybe-disabled",
        "class Test { int f(){int x; assert (x=1)>0; return x;} }",
        ["might not have been initialized"],
    ),
    (
        "finally-reassigns-final",
        "class Test { void f(){ final int x; try {x=1;} finally {x=2;} } }",
        ["might already have been assigned"],
    ),
    (
        "protected-super-constructor",
        "class Test extends java.io.FilterInputStream { Test(){super(null);} }",
        [],
    ),
    (
        "protected-direct-constructor",
        "class Test extends java.io.FilterInputStream { Test(){super(null);} Object f(){return new java.io.FilterInputStream(null);} }",
        ["not accessible"],
    ),
    (
        "protected-anonymous-constructor",
        "class Test { Object f(){return new java.io.FilterInputStream(null){};} }",
        [],
    ),
    (
        "lambda-inferred-from-call",
        'import java.util.function.*; class Test { static <T> T get(Supplier<T> s){return s.get();} int n(){return get(()->" x ".trim()).length();} }',
        [],
    ),
    (
        "lambda-capture-after-repeated-assignment",
        "class Test { void f(boolean repeat){int x; do { x=1; } while(repeat); Runnable r=()->System.out.println(x); } }",
        ["must be final or effectively final"],
    ),
    (
        "lambda-capture-after-single-loop-assignment",
        "class Test { void f(){int x; while(true){ x=1; break; } Runnable r=()->System.out.println(x); } }",
        [],
    ),
    (
        "lambda-reassigned-capture",
        "class Test { void f(){ int x=1; Runnable r=()->System.out.println(x); x=2; } }",
        ["must be final or effectively final"],
    ),
    (
        "lambda-branch-assigned-capture",
        "class Test { Runnable f(boolean b){ int x; if(b) x=1; else x=2; return ()->System.out.println(x); } }",
        [],
    ),
    (
        "blank-final-reassignment",
        "class Test { int f(boolean b){final int x; if(b)x=1; x=2; return x;} }",
        ["variable 'x' might already have been assigned"],
    ),
    (
        "blank-final-branch-assignment",
        "class Test { int f(boolean b){final int x; if(b)x=1; else x=2;return x;} }",
        [],
    ),
    (
        "lambda-abrupt-value-body",
        "import java.util.function.Supplier; class Test { int f(Supplier<Integer> s){return s.get();} int g(){return f(()->{throw new IllegalStateException();});} }",
        [],
    ),
    (
        "lambda-null-result-overload",
        "import java.util.function.*; class Test { boolean f(IntSupplier s){return false;} int f(Supplier<String> s){return 1;} int g(){return f(()->null);} }",
        [],
    ),
    (
        "exact-method-reference-specificity",
        "import java.util.function.*; class Test { static String get(){return \"ok\";} int f(Supplier<String> s){return 1;} boolean f(CallableText s){return false;} interface CallableText { Object get(); } int g(){return f(Test::get);} }",
        [],
    ),
    (
        "inexact-method-reference-ambiguity",
        "import java.util.function.*; class Test { static int n(String s){return 1;} static int n(long n){return 2;} int f(Function<String,Integer> v){return 0;} int f(DoubleFunction<Integer> v){return 1;} int g(){return f(Test::n);} }",
        ["ambiguous call"],
    ),
    (
        "external-wildcard-return",
        "import java.util.List; class Test { Number f(List<? extends Number> xs){return xs.get(0);} }",
        [],
    ),
    (
        "external-super-write",
        "import java.util.List; class Test { void f(List<? super Integer> xs){xs.add(1);} }",
        [],
    ),
    (
        "external-extends-write",
        "import java.util.List; class Test { void f(List<? extends Number> xs){xs.add(1);} }",
        ["no applicable overload"],
    ),
    (
        "external-raw-return",
        "import java.util.List; class Test { Object f(List xs){return xs.get(0);} }",
        [],
    ),
    (
        "external-contextual-generic-result",
        "import java.util.*; class Test { List<String> a = Collections.emptyList(); }",
        [],
    ),
    (
        "constant-condition-assignment",
        "class Test { int f(){int x;if (1<2)x=1;return x;} }",
        [],
    ),
    (
        "finally-assigns-on-break",
        "class Test { int f(){int x;while(true){ try {break;} finally{x=1;} }return x;} }",
        [],
    ),
    (
        "finally-does-not-assign",
        "class Test { int f(boolean b){int x;while(true){ try {break;} finally{if(b)x=1;} }return x;} }",
        ["might not have been initialized"],
    ),
    (
        "bound-receiver-unassigned",
        "import java.util.function.IntSupplier; class Test { IntSupplier f(){String x; return x::length;} }",
        ["variable 'x' might not have been initialized"],
    ),
    (
        "checked-method-reference",
        "class Test { static void f() throws java.io.IOException {} Runnable r=Test::f; }",
        ["method reference 'f'"],
    ),
    (
        "allowed-checked-method-reference",
        "import java.util.concurrent.Callable; class Test { static String f() throws java.io.IOException {return \"ok\";} Callable<String> c=Test::f; }",
        [],
    ),
    (
        "lambda-contextual-generic-result",
        "import java.util.function.Supplier; class Test { static <T> T f(Supplier<T> s){return s.get();} String g(){return f(()->null);} }",
        [],
    ),
    (
        "lambda-overload-long-result",
        "import java.util.function.*; class Test { boolean f(IntSupplier v){return false;} int f(LongSupplier v){return 1;} int g(){return f(()->1L);} }",
        [],
    ),
    (
        "external-generic-return",
        "import java.util.List; class Test { String f(List<String> list){return list.get(0);} }",
        [],
    ),
    (
        "external-inherited-generic-return",
        "import java.util.ArrayList; class Test { String f(ArrayList<String> list){return list.iterator().next();} }",
        [],
    ),
    (
        "external-generic-invalid-return",
        "import java.util.List; class Test { Integer f(List<String> list){return list.get(0);} }",
        ["cannot return 'java.lang.String'"],
    ),
    (
        "external-generic-assignment",
        "import java.util.*; class Test { List<String> f(){return new ArrayList<String>();} }",
        [],
    ),
    (
        "external-generic-invariant",
        "import java.util.*; class Test { List<Integer> f(ArrayList<String> a){return a;} }",
        ["cannot return"],
    ),
    (
        "external-wildcard-assignment",
        "import java.util.*; class Test { List<? extends Number> f(List<Integer> a){return a;} }",
        [],
    ),
    (
        "external-generic-method",
        "import java.util.*; class Test { String f(){return Collections.singletonList(\"ok\").get(0);} }",
        [],
    ),
    (
        "unassigned-read",
        "class Test { int f(){int x; return x;} }",
        ["variable 'x' might not have been initialized"],
    ),
    (
        "assigned-at-join",
        "class Test { int f(boolean b){int x; if(b)x=1;else x=2;return x;} }",
        [],
    ),
    (
        "unassigned-at-join",
        "class Test { int f(boolean b){int x; if(b)x=1;return x;} }",
        ["variable 'x' might not have been initialized"],
    ),
    (
        "assigned-only-normal-path",
        "class Test { int f(boolean b){int x;if(b)return 0;else x=2;return x;} }",
        [],
    ),
    (
        "unassigned-in-short-circuit",
        "class Test { int f(boolean b){int x;if(b && (x=2)>0){}return x;} }",
        ["variable 'x' might not have been initialized"],
    ),
    (
        "assigned-by-short-circuit-condition",
        "class Test { int f(boolean b){int x;if(b && (x=2)>0)return x;return 0;} }",
        [],
    ),
    (
        "unassigned-member-receiver",
        "class Test { int f(){String s;return s.length();} }",
        ["variable 's' might not have been initialized"],
    ),
    (
        "unassigned-compound",
        "class Test { void f(){int x;x+=1;} }",
        ["variable 'x' might not have been initialized"],
    ),
    (
        "assigned-by-do",
        "class Test { int f(){int x;do{x=1;}while(false);return x;} }",
        [],
    ),
    (
        "assigned-on-loop-break",
        "class Test { int f(){int x;while(true){x=1;break;}return x;} }",
        [],
    ),
    (
        "assigned-in-switch",
        "class Test { int f(int i){int x; switch(i){case 1:x=1;break;default:x=2;}return x;} }",
        [],
    ),
    (
        "unbound-reference",
        "import java.util.function.Function; class Test { Function<String,Integer> f=String::length; int g(){return f.apply(\"ok\");} }",
        [],
    ),
    (
        "bound-reference",
        "import java.util.function.IntSupplier; class Test { IntSupplier f(){ String s=\"ok\"; return s::length; } }",
        [],
    ),
    (
        "static-reference",
        "import java.util.function.Function; class Test { Function<String,Integer> f=Integer::valueOf; }",
        [],
    ),
    (
        "generic-method-reference",
        "import java.util.*; import java.util.function.Supplier; class Test { Supplier<List<String>> f=Collections::emptyList; }",
        [],
    ),
    (
        "constructor-reference",
        "import java.util.function.IntFunction; class Test { Test(int n){} IntFunction<Test> f=Test::new; }",
        [],
    ),
    (
        "array-reference",
        "import java.util.function.IntFunction; class Test { IntFunction<String[]> f=String[]::new; }",
        [],
    ),
    (
        "invalid-reference-arguments",
        "import java.util.function.IntSupplier; class Test { IntSupplier f=String::length; }",
        ["method reference 'length'"],
    ),
    (
        "invalid-reference-return",
        "import java.util.function.Supplier; class Test { Supplier<String> f=\"test\"::length; }",
        ["method reference 'length'"],
    ),
    (
        "lambda-overload-arity",
        "import java.util.function.*; class Test { int f(IntSupplier a){return a.getAsInt();} int f(IntUnaryOperator a){return a.applyAsInt(0);} int g(){return f(x->x+1);} }",
        [],
    ),
    (
        "lambda-overload-primitive-result",
        "import java.util.function.*; class Test { int f(IntSupplier a){return a.getAsInt();} boolean f(Supplier<Integer> a){return true;} int g(){return f(()->1);} }",
        [],
    ),
    (
        "lambda-overload-explicit-param",
        "class Test { interface A{int f(int n);} interface B{int f(String s);} int m(A a){return 1;} boolean m(B b){return false;} int g(){return m((int x)->x);} }",
        [],
    ),
    (
        "lambda-overload-ambiguous",
        "class Test { interface A{int f(int n);} interface B{int f(String s);} int m(A a){return 1;} int m(B b){return 2;} int g(){return m(x->1);} }",
        ["ambiguous call"],
    ),
    (
        "lambda-generic-result",
        "import java.util.function.Supplier; class Test { static <T> T f(Supplier<T> s){return s.get();} int g(){return f(()->1);} }",
        [],
    ),
    (
        "lambda-invalid-body",
        "import java.util.function.IntUnaryOperator; class Test { int f(IntUnaryOperator a){return a.applyAsInt(1);} int g(){return f(x->\"wrong\");} }",
        ["incompatible types"],
    ),
    (
        "method-reference-argument",
        "import java.util.function.*; class Test { int f(ToIntFunction<String> a){return a.applyAsInt(\"a\");} int g(){return f(String::length);} }",
        [],
    ),
    (
        "lambda-body",
        "class Test { Runnable task = () -> missing(); }",
        ["no applicable overload of 'missing'"],
    ),
    (
        "lambda-target",
        "import java.util.function.IntUnaryOperator; class Test { IntUnaryOperator f() { return x -> x + 1; } }",
        [],
    ),
    (
        "invalid-compound-assignment",
        "class Test { void f(){ int x = 0; x += true; } }",
        ["invalid operand types for 'compound assignment'"],
    ),
    (
        "increment-final",
        "class Test { void f(){ final int x = 0; x++; } }",
        ["cannot assign a value to final variable"],
    ),
    (
        "static-type-import",
        "import static java.util.Map.Entry; class Test { Entry entry; }",
        [],
    ),
    (
        "invalid-static-import",
        "import static java.lang.Math.doesNotExist; class Test {}",
        ["cannot resolve 'java.lang.Math.doesNotExist'"],
    ),
    (
        "enum-switch",
        "enum Color { RED, BLUE } class Test { int f(Color c) { switch (c) { case RED:return 1; default:return 0; } } }",
        [],
    ),
    (
        "catch-checked",
        "class Test { int f(){ try { throw new RuntimeException(); } catch (RuntimeException e) { return 1; } } }",
        [],
    ),
    (
        "jump-return",
        "class Test { int f(){ return 1; int x = 2; } }",
        ["unreachable statement"],
    ),
    (
        "overlapping-locals",
        "class Test { void f(int x){ { int x = 2; } } }",
        ["duplicate declaration", "conflicting declaration is here"],
    ),
    (
        "invalid-cast",
        "class Test { int x = (int)true; }",
        ["cannot cast boolean to int"],
    ),
    (
        "invalid-throw",
        'class Test { void f(){ throw "not an exception"; } }',
        ["not a subtype of java.lang.Throwable"],
    ),
    (
        "invalid-instantiation",
        "interface I {} class Test { I i = new I(); }",
        ["cannot be instantiated"],
    ),
    (
        "duplicate-switch",
        "class Test { int f(int x){ switch(x) {case 1 + 2:return 1;case 3:return 2;default:return 0;} } }",
        ["duplicate switch label"],
    ),
    (
        "invalid-switch",
        "class Test { void f(long x){ switch (x) {default:return;} } }",
        ["cannot be used as the type of a switch selector"],
    ),
    (
        "simple",
        "class Test { int x = 1; int f(int a) { int x = a + 2; return x; } }",
        [],
    ),
    (
        "runtime-core-classes",
        "class Test { public static void main(String[] args) { System.out.println(\"Hello\"); } }",
        [],
    ),
    (
        "inherit",
        "class Base { int x; Base make(){ return this; } } class Test extends Base { int f(){ return make().x + super.x; } }",
        [],
    ),
    (
        "boxing",
        "class Test { int f(Integer x) {return x;} int f(long x) {return 1;} int g(){return f(1)+f(Integer.valueOf(1));} }",
        [],
    ),
    (
        "varargs",
        "class Test { int f(int... x) {return x.length;} int g(){return f(1,2);} }",
        [],
    ),
    (
        "generics",
        "class Test { static <T> T id(T x){return x;} int f(){return id(\"x\").length();} }",
        [],
    ),
    (
        "fields",
        "class Test { static final int A = Test.B; static final int B = 12; static final byte C=A; }",
        [],
    ),
    (
        "static-import",
        "import static java.lang.Math.abs; class Test { int f(){return abs(-1);} }",
        [],
    ),
    (
        "arrays",
        "class Test { int[] a = {1,2}; int[][] b = new int[3][]; int g() { return b[1][2]; } }",
        [],
    ),
    (
        "local-constant",
        "class Test { int f(){ final int local = 1; byte b = local; return b; } }",
        [],
    ),
    (
        "unresolved",
        "class Test { int f(){ return missing; } }",
        ["cannot resolve","missing"],
    ),
    (
        "static",
        "class Test { int x; static int f(){return x;} }",
        ["non-static member"],
    ),
    (
        "overload",
        "class Test { int f(int a) {return a;} int g(){return f(true);} }",
        ["no applicable overload","boolean","candidates"],
    ),
    (
        "ambiguous",
        "class Test { int f(String a) {return 1;} int f(Integer a) {return 2;} int g(){return f(null);} }",
        ["ambiguous call","java.lang.String","java.lang.Integer"],
    ),
    (
        "type",
        "class Test { int a = true; int f(){ byte b = 128; return \"text\"; } }",
        ["boolean cannot be converted to int","int cannot be converted to byte","cannot return"],
    ),
    (
        "conditions",
        "class Test { int f() { if (1) { return 2; } return 3; } }",
        ["condition must have type boolean"],
    ),
    (
        "field-missing",
        "class Test { Test obj; int f(){return obj.missing;} }",
        ["cannot resolve","missing"],
    ),
    (
        "inheritance",
        "final class Base {} class Test extends Base {}",
        ["cannot be a supertype"],
    ),
    (
        "duplicate",
        "class Test { int x; int x; int f(){int a=1; int a=2; return 1;} }",
        ["duplicate declaration"],
    ),
    (
        "missing-return",
        "class Test { int f(){ int a=1; } }",
        ["missing return value"],
    ),
    (
        "operators",
        "class Test { int a = 1 << 0.5; boolean b = 1 && true; double c = ~1.0; }",
        ["invalid operand","double","boolean"],
    ),
    (
        "private",
        "class Base { private int x; } class Test { int f(Base a){return a.x;} }",
        ["not accessible"],
    ),
    (
        "forward",
        "class Test { static final int A=B; static final int B=2; }",
        ["illegal forward reference"],
    ),
    (
        "constructor",
        "class Test { Test(int a){} static Test f(){return new Test(true);} }",
        ["no applicable overload"],
    ),
    (
        "try",
        "class Test { void f() { try { missing(); } catch (RuntimeException e) {} } }",
        ["no applicable overload"],
    ),
    (
        "switch",
        "class Test { int f(int i){ switch(i){case 1:return missing;default:return 0;} } }",
        ["cannot resolve"],
    ),
    (
        "void",
        "class Test { void f(){return 1;} }",
        ["cannot return"],
    ),
    (
        "unknown-qualifier",
        "class Test { int f(){return Missing.value;} }",
        ["cannot resolve 'Missing'"],
    ),
    (
        "unknown-receiver-call",
        "class Test { int f(){return Missing.make();} }",
        ["cannot resolve 'Missing'"],
    ),
    (
        "missing-type",
        "class Test { Unknown field; }",
        ["cannot resolve 'Unknown'"],
    ),
    (
        "unicode-site",
        "class Test {\n    int f() { return 名字; }\n}",
        ["2:","cannot resolve","\\u540D\\u5B57"],
    ),
    (
        "static-member-instance",
        "class Test { int n; static int f(){return Test.n;} }",
        ["non-static member"],
    ),
    (
        "exact-before-boxing",
        "class Test { int f(long x){return 0;} boolean f(Integer x){return true;} int g(){return f(1);} }",
        [],
    ),
    (
        "final-assignment",
        "class Test { void f(){ final int x = 1; x = 2; } }",
        ["cannot assign a value to final variable"],
    ),
    (
        "constructor-ok",
        "class Base { Base(int x){} } class Test extends Base { Test(){this(1);} Test(int x){super(x);} Test f(){return new Test();} }",
        [],
    ),
    (
        "array-index",
        "class Test { int f(int[] a){return a[1.5];} }",
        ["array index","double"],
    ),
    (
        "catch-variable",
        "class Test { Throwable f() { try { return null; } catch (RuntimeException e) { return e; } } }",
        [],
    ),
    (
        "invalid-jump",
        "class Test { void f(){break;} }",
        ["no matching target"],
    ),
    (
        "labeled-loop",
        "class Test { void f(){ label: for (int i=0;i<3;i++) { if (i==1) continue label; break label; } } }",
        [],
    ),
    (
        "constant-shift",
        "class Test { static final byte A=(1<<33)|1; static final byte B=(-4 >> 1); static final byte C = 1<2 ? 4 : 5; }",
        [],
    ),
    (
        "constant-string",
        "class Test { static final String S=\"a\"+'b'+1; static final boolean B=S==\"ab1\"; }",
        [],
    ),
    (
        "enum-field",
        "enum Color {RED, BLUE} class Test { Color c=Color.RED; }",
        [],
    ),
    (
        "blank-final-constructor",
        "class Test { final int n; Test(int x){n=x;} }",
        [],
    ),
    (
        "mixed-failures",
        "class Test {\n  int x = true;\n  byte y = 130;\n  void run() { nope(); }\n}",
        ["2:","3:","4:","boolean cannot be converted to int","int cannot be converted to byte","no applicable overload"],
    ),
]


def run(executable, *args, env=None):
    return subprocess.run(
        [str(executable), *map(str, args)],
        capture_output=True, text=True, encoding="utf-8", errors="replace",
        env=env, timeout=30,
    )


def check_release(compiler, javac, env):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        source = root / "ReleaseApi.java"
        for name, level, expression, major in (
            ("release-8-rejects-list-of", "8", "java.util.List.of(1)", None),
            ("release-8-accepts-arrays-as-list", "8", "java.util.Arrays.asList(1)", 52),
            ("release-9-accepts-list-of", "9", "java.util.List.of(1)", 53),
            ("release-9-nested-type-in-platform-module", "9", "java.awt.geom.Point2D.Double.class", 53),
        ):
            source.write_text(
                f"class ReleaseApi {{ static Object values() {{ return {expression}; }} }}", encoding="utf-8")
            output_dir = root / name
            actual = run(compiler, "--compile", "--release", level, "-o", output_dir, source, env=env)
            reference_dir = root / f"{name}-reference"
            reference = run(javac, "-Xlint:-options", "--release", level, "-d", reference_dir, source)
            class_file = output_dir / "ReleaseApi.class"
            output = actual.stdout + actual.stderr
            if major is None:
                passed = (actual.returncode != 0 and reference.returncode != 0
                          and not class_file.exists() and "no applicable overload" in output)
            else:
                passed = (actual.returncode == reference.returncode == 0 and class_file.is_file()
                          and int.from_bytes(class_file.read_bytes()[6:8], "big") == major)
            yield name, None if passed else (name, output, reference.stdout + reference.stderr)

        descriptor = root / "module-info.java"
        descriptor.write_text("module release.test { requires java.sql; }", encoding="utf-8")
        source.write_text("package example; class ReleaseApi { java.sql.Connection value; }", encoding="utf-8")
        output_dir = root / "release-module"
        actual = run(compiler, "--compile", "--release", "9", "-o", output_dir, descriptor, source, env=env)
        reference = run(javac, "--release", "9", "-d", root / "module-reference", descriptor, source)
        passed = (actual.returncode == reference.returncode == 0
                  and (output_dir / "module-info.class").is_file()
                  and (output_dir / "example" / "ReleaseApi.class").is_file())
        name = "release-9-resolves-platform-module"
        yield name, None if passed else (name, actual.stdout + actual.stderr, reference.stdout + reference.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("javac", type=Path, help="Path to the reference JDK javac executable")
    parser.add_argument("--jobs", type=int, default=1, help="Number of independent test cases to run in parallel")
    options = parser.parse_args()
    compiler = options.compiler.resolve()
    javac = options.javac.resolve()
    env = {**os.environ, "JAVA_HOME": str(javac.parent.parent)}

    def check(case):
        name, source, diagnostics, *levels = case
        level = levels[0] if levels else "8"
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "Test.java"
            path.write_text(source, encoding="utf-8")
            # Standard Java comparisons must not inherit extensions such as unchecked-throws.
            actual = run(compiler, "--no-extensions", "--inspect", "--no-output", "--source", level, path, env=env)
            reference = run(javac, "-Xlint:-options", "-encoding", "UTF-8", "--release", level, path)
            if actual.returncode == reference.returncode == 0 and not diagnostics:
                lowered = run(compiler, "--no-extensions", "--compile", "--no-output", "--source", level, path, env=env)
                if lowered.returncode:
                    return name, (name, lowered.stdout + lowered.stderr, reference.stderr)
        output = actual.stdout + actual.stderr
        if ((actual.returncode == 0) != (reference.returncode == 0)
                or (actual.returncode == 0) == bool(diagnostics)
                or any(message not in output for message in diagnostics)):
            return name, (name, output, reference.stderr)
        return name, None

    failures = []
    release_cases = list(check_release(compiler, javac, env))
    for name, failure in release_cases:
        if failure:
            failures.append(failure)
        print(f"{'FAIL' if failure else 'PASS'} {name}")

    with ThreadPoolExecutor(max_workers=options.jobs) as executor:
        for name, failure in executor.map(check, CASES):
            if failure:
                failures.append(failure)
            print(f"{'FAIL' if failure else 'PASS'} {name}")

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        base = root / "Base.java"
        child = root / "Child.java"
        base.write_text("class Base { static final int C = 1; }", encoding="utf-8")
        child.write_text("class Child extends Base { byte value = C; }", encoding="utf-8")
        for name, action in (
            ("multifile-inspect", ["--inspect", "--no-output"]),
            ("compile-no-output", ["--compile", "--no-output"]),
        ):
            actual = run(compiler, *action, child, base, env=env)
            if actual.returncode or list(root.glob("*.class")):
                failures.append((name, actual.stdout + actual.stderr, ""))
            print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

        corrupt = root / "Broken.class"
        corrupt.write_bytes(b"bad")
        child.write_text("class Child { Broken field; }", encoding="utf-8")
        actual = run(compiler, "--inspect", "--no-output", "-cp", root, child, env=env)
        output = actual.stdout + actual.stderr
        if not actual.returncode or "Broken.class" not in output or "byte" not in output:
            failures.append(("corrupt-classpath", output, ""))
        print(f"{'FAIL' if failures and failures[-1][0] == 'corrupt-classpath' else 'PASS'} corrupt-classpath")

    extension_cases = (
        ("keyword-identifiers",
         "class Test { int new; int make() { int new; new = 1; int return = new; "
         "return += 2; this.new = return; Object value = new Object(); "
         "int[] numbers = new int[1]; return this.new; } }"),
        ("numeric-start-identifiers",
         "class Test { int 1field; int 2method() { return this.1field; } "
         "double use() { int 3local = 2; this.1field = 3local; return this.2method() + .5; } }"),
    )
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        source = root / "Test.java"
        for extension, java in extension_cases:
            name = f"extension-{extension}"
            source.write_text(java, encoding="utf-8")
            out = root / extension
            enabled = run(compiler, "--compile", f"-ext:{extension}", "-o", out, source, env=env)
            disabled = run(compiler, "--compile", "--no-extensions", "--no-output", source, env=env)
            failed = enabled.returncode != 0 or not (out / "Test.class").is_file() or disabled.returncode == 0
            if failed:
                failures.append((name, enabled.stdout + enabled.stderr, disabled.stdout + disabled.stderr))
            print(f"{'FAIL' if failed else 'PASS'} {name}")

    public_type_cases = (
        ("public-types-standard", "public class Test {} class Other {}", "", None, ["Test", "Other"]),
        ("public-type-name-mismatch", "public class Other {}", "", "must be declared in", []),
        ("public-type-allow-mismatch", "public class Other {}", "public-class-name-mismatch", None, ["Other"]),
        ("multiple-public-requires-flag", "public class Test {} public class Other {}",
         "public-class-name-mismatch", "Only one public top-level type", []),
        ("multiple-public-requires-name-mismatch", "public class Test {} public class Other {}",
         "multiple-public-classes", "must be declared in", []),
        ("multiple-public-classes", """package mixed;
            import java.util.List;
            public class Test { List<Other> values; }
            public class Other { List<Test> values; }
        """, "multiple-public-classes,public-class-name-mismatch", None, ["mixed/Test", "mixed/Other"]),
    )
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        source = root / "Test.java"
        for name, java, extensions, expected, classes in public_type_cases:
            source.write_text(java, encoding="utf-8")
            out = root / name
            flags = [f"-ext:{extensions}"] if extensions else []
            actual = run(compiler, "--compile", "--no-extensions", *flags, "-o", out, source, env=env)
            output = actual.stdout + actual.stderr
            emitted = {path.relative_to(out).with_suffix("").as_posix() for path in out.rglob("*.class")}
            failed = ((actual.returncode != 0) != (expected is not None)
                      or (expected is not None and expected not in output)
                      or emitted != set(classes))
            if failed:
                failures.append((name, output, expected or str(classes)))
            print(f"{'FAIL' if failed else 'PASS'} {name}")

    default_parameter_cases = (
        ("default-parameters-run", """class Test {
            static final int BASE = 2;
            static int counter;
            int seed = 4;
            int runtime(int x, int y = ++counter + x + seed, int z = y * 2) { return z; }
            static int capture(int x, java.util.function.IntSupplier y = () -> x + 1) { return y.getAsInt(); }
            static int mutate(int x, int y = ++x) { return x * 10 + y; }
            static long scale(int x, long factor = BASE + 3, String label = null) {
                return x * factor + (label == null ? 0 : label.length());
            }
            static int choose(int x) { return x; }
            static int choose(int x, int y = 3) { return x + y; }
            static int small(byte b = 10) { return b; }
            public static void main(String[] args) {
                System.out.println(scale(2) + "," + scale(3, 4) + "," + scale(2, 3, "ok")
                    + "," + scale(choose(2)) + "," + small());
                Test t = new Test();
                System.out.println(t.runtime(++counter) + "," + t.runtime(++counter, 7)
                    + "," + counter + "," + capture(3) + "," + mutate(3));
            }
        }""", None),
        ("default-parameters-gap", "class Test { void f(int a = 1, int b) {} }", "only trailing parameters"),
        ("default-parameters-varargs", "class Test { void f(int a = 1, int... b) {} }", "non-varargs method"),
        ("default-parameters-constructor", "class Test { Test(int a = 1) {} }", "constructors do not support defaults"),
        ("default-parameters-type", 'class Test { void f(int a = "x") {} }', "cannot be converted"),
        ("default-parameters-later-reference", "class Test { static void f(int a = b, int b = 2) {} }",
         "cannot resolve 'b'"),
        ("default-parameters-ambiguous", "class Test { void f(int a = 1) {} void f(long a = 1) {} void g() { f(); } }",
         "ambiguous"),
    )
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        source = root / "Test.java"
        for name, java, expected in default_parameter_cases:
            source.write_text(java, encoding="utf-8")
            actual = run(compiler, "--compile", "-ext:default-parameters", "-o", root, source, env=env)
            output = actual.stdout + actual.stderr
            if expected is None:
                checked = run(javac.with_stem("java"), "-Xverify:all", "-cp", root, "Test", env=env)
                failed = (actual.returncode != 0 or checked.returncode != 0
                          or checked.stdout.splitlines() != ["10,12,8,10,10", "14,14,3,4,44"])
                output += checked.stdout + checked.stderr
                disabled = run(compiler, "--compile", "--no-extensions", "--no-output", source, env=env)
                failed |= disabled.returncode == 0
            else:
                failed = actual.returncode == 0 or expected not in output
            if failed:
                failures.append((name, output, expected or "10,12,8,10,10\n14,14,3,4,44"))
            print(f"{'FAIL' if failed else 'PASS'} {name}")

    with tempfile.TemporaryDirectory() as directory:
        name = "default-parameters-inline-bytecode"
        root = Path(directory)
        source = root / "Test.java"
        source.write_text("""public class Test {
            static int calls;
            static int next() { return ++calls; }
            static int constant(int x = 7) { return x; }
            static int runtime(int x = next() + 10) { return x; }
            static int dependent(int x, int y = x + 1) { return y; }
            public static void main(String[] args) {
                System.out.println(constant() + "," + runtime() + "," + runtime(4) + "," + calls + "," + dependent(8));
            }
        }""", encoding="utf-8")
        actual = run(compiler, "--compile", "-ext:default-parameters", "-o", root, source, env=env)
        checked = run(javac.with_stem("java"), "-Xverify:all", "-cp", root, "Test", env=env)
        dump = run(javac.with_stem("javap"), "-c", "-p", root / "Test.class")
        failed = (actual.returncode != 0 or checked.returncode != 0 or checked.stdout.strip() != "7,11,4,1,9"
                  or dump.returncode != 0 or "cppjavac-default-" in dump.stdout
                  or "Method constant:(I)I" not in dump.stdout or "Method runtime:(I)I" not in dump.stdout)
        if failed:
            failures.append((name, actual.stdout + actual.stderr + checked.stdout + checked.stderr + dump.stdout,
                             "7,11,4,1,9 and direct calls to the original methods"))
        print(f"{'FAIL' if failed else 'PASS'} {name}")

    goto_cases = (
        ("goto-uninitialized-local", 'goto LABEL; String hhh = "HHH"; LABEL: System.out.println(hhh);',
         "variable 'hhh' might not have been initialized"),
        ("goto-assigned-after-label", 'goto LABEL; String hhh = "skipped"; LABEL: hhh = "ok"; '
         'System.out.println(hhh); default();', None),
        ("goto-missing-label", "goto LABEL;", "requires a unique label"),
        ("goto-backward-label", 'int n = 0; LABEL: ++n; if (n < 3) goto LABEL; '
         'if (n == 3) System.out.println("ok"); default();', None),
        ("goto-outer-finally", 'try { goto LABEL; } finally { System.out.println("ok"); } LABEL: default();', None),
        ("goto-conditional-uninitialized", 'int n; if (args.length == 0) goto LABEL; n = 1; '
         'LABEL: System.out.println(n);', "might not have been initialized"),
        ("goto-repeated-final", "final int n; LABEL: n = 1; goto LABEL;", "might already have been assigned"),
        ("goto-into-nested-block", 'goto LABEL; { System.out.println("skipped"); '
         '{ LABEL: System.out.println("ok"); } } default();', None),
        ("goto-between-siblings", '{ goto LABEL; } System.out.println("skipped"); { String value = "skipped"; '
         'LABEL: value = "ok"; System.out.println(value); } default();', None),
        ("goto-backward-without-fallthrough", 'String value = "ok"; goto FIRST; '
         '{ BACK: System.out.println(value); goto END; } FIRST: goto BACK; END: default();', None),
        ("goto-backward-across-siblings", 'int n = 0; { BACK: n++; } '
         '{ if (n < 2) goto BACK; } if (n == 2) System.out.println("ok"); default();', None),
        ("goto-into-nested-uninitialized", 'goto LABEL; { String value = "skipped"; '
         'LABEL: System.out.println(value); }', "might not have been initialized"),
        ("goto-cannot-carry-out-of-scope-local", '{ String value = "old"; goto OUT; '
         'BACK: System.out.println(value); return; } OUT: goto BACK;', "might not have been initialized"),
        ("goto-into-try", "goto LABEL; try { LABEL: ; } finally { }", "requires a unique label"),
        ("goto-into-synchronized", "goto LABEL; synchronized (args) { LABEL: ; }", "requires a unique label"),
    )
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        source = root / "Test.java"
        for name, body, expected in goto_cases:
            source.write_text('class Test { public static void main(String[] args) { '
                              'if (!new Constructed().value.equals("ok")) throw new AssertionError(); '
                              + body + ' } static void default(int value = 12) { System.out.println(value); }'
                              + ' static class Constructed { String value; Constructed() { goto FIRST; '
                                '{ BACK: value = "ok"; goto END; } FIRST: goto BACK; END: ; } } }',
                              encoding="utf-8")
            actual = run(compiler, "--compile", "-ext:goto,keyword-identifiers,default-parameters",
                         "-o", root, source, env=env)
            output = actual.stdout + actual.stderr
            if expected is None:
                checked = run(javac.with_stem("java"), "-Xverify:all", "-cp", root, "Test", env=env)
                failed = actual.returncode != 0 or checked.returncode != 0 or checked.stdout.splitlines() != ["ok", "12"]
                output += checked.stdout + checked.stderr
            else:
                failed = actual.returncode == 0 or expected not in output or "unordered_map::at" in output
            if failed:
                failures.append((name, output, expected or "ok\n12"))
            print(f"{'FAIL' if failed else 'PASS'} {name}")

    recovery_actions = ("--compile", "--inspect")
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        broken = root / "Broken.java"
        broken.write_text(
            "class Broken {\n"
            "  # int invalid = ;\n"
            r"  // \u00G0" "\n"
            "  MissingInBroken field;\n",
            encoding="utf-8",
        )
        other = root / "Other.java"
        other.write_text("class Other { MissingInOther field; }", encoding="utf-8")
        output_dir = root / "out"
        expected = (
            "File or directory not found", "unrecognized token", "invalid Unicode escape",
            "Expected an expression, found ';'", "Expected '}', found end of file",
            "cannot resolve 'MissingInBroken'", "cannot resolve 'MissingInOther'",
        )
        for action in recovery_actions:
            name = f"frontend-error-recovery-{action[2:]}"
            actual = run(compiler, action, "--verbose", "-o", output_dir, root / "Absent.java", broken, other, env=env)
            output = re.sub(r"\x1b\[[0-9;]*m", "", actual.stdout + actual.stderr)
            failed = (actual.returncode == 0 or any(message not in output for message in expected)
                      or output.count("fatal error: Compiler terminated.") != 1
                      or any(stage in output for stage in ("Lowering ", "Binding ", "Assembling bytecode"))
                      or any(output_dir.rglob("*")))
            if failed:
                failures.append((name, output, ""))
            print(f"{'FAIL' if failed else 'PASS'} {name}")

    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "Test.java"
        path.write_text("""package lowering;
import java.util.function.IntUnaryOperator;
class Test {
    static final int BASE = 3 * 4;
    static final String PREFIX = "a" + "b";
    int calls;
    Test touch() { ++calls; return this; }
    int effect() { return touch().BASE; }
    int folded() { final int n = 5; return Test.BASE + (n << 1); }
    String text() { return PREFIX + (1 + 2); }
    String dynamicText(int value) { return PREFIX + value; }
    public static void main(String[] args) {
        char[] a = null;
        System.out.println("x=" + a);
        a = new char[]{'a'};
        System.out.println(("x=" + a).startsWith("x=[C@"));
    }
    String 名字() { return "中文🌱\\n"; }
    int loop(int[] values) {
        int total = 0;
        outer: for (int value : values) {
            if (value == 0) continue outer;
            total += value;
        }
        return total;
    }
    int abs(int value) { return java.lang.Math.abs(value); }
    IntUnaryOperator lambda(int n) { return value -> value + n; }
    Runnable classes() {
        class Local implements Runnable { public void run() {} }
        return new Runnable() { public void run() { new Local().run(); } };
    }
}
""", encoding="utf-8")
        extra = Path(directory) / "Other.java"
        extra.write_text("package lowering; class Other { int value() { return Test.BASE; } }", encoding="utf-8")
        output = Path(directory) / "output"
        name = "symbolic-ast-lowering"
        actual = run(compiler, "--inspect", "-o", output, path, extra, env=env)
        sast = output / "Test.sast"
        other_sast = output / "Other.sast"
        tree = sast.read_text(encoding="utf-8") if sast.is_file() else ""
        other_tree = other_sast.read_text(encoding="utf-8") if other_sast.is_file() else ""
        required = [
            r"declares #\d+ 'lowering.Test.BASE' type=int constant=12",
            r"Value  IntExpr @\d+ type=int constant=22 Value=22",
            r'Value  StringExpr @\d+ .*constant="ab3"',
            r"'lowering.Test.名字'",
            r'Value  StringExpr @\d+ .*constant="中文🌱\\n"',
            r"Receiver  CallExpr @\d+ .*invokes #\d+ 'lowering.Test.touch'",
            r"TypeReference @\d+ refers #\d+ 'java.lang.Math'",
            r"invokes #\d+ 'java.lang.Math.abs'\(int\) -> int",
            r"ArrayLength @\d+ type=int",
            r"Statement  ForStatement @(\d+)[\s\S]*?ContinueStatement @\d+ .*target=@\1\b",
            r"UpdateValueExpr @\d+ type=int target=@\d+",
            r"NewExpr @\d+ .*invokes #\d+ 'lowering.Test\$cppjavac-lambda-class",
            r"'lowering.Test.loop.cppjavac-length'",
            r"'lowering.Test\$cppjavac-local\d+-Local'",
            r"'lowering.Test\$cppjavac-anonymous\d+'",
            r"'java.lang.StringBuilder.append'",
        ]
        missing = [pattern for pattern in required if not re.search(pattern, tree)]
        forbidden = ("TypeNamePart", "EnhancedForStatement", "LambdaExpr")
        if "'lowering.Other'" not in other_tree or "'lowering.Other'" in tree or "'lowering.Test'" in other_tree:
            missing.append("one .sast per compilation unit")
        if "CompilationUnit @" in actual.stdout:
            missing.append("no symbolic AST on stdout")
        if list(output.glob("*stringConcat*")):
            missing.append("no generated string concatenation helper")
        source_view = output / "Test.sast.java"
        rendered = source_view.read_text(encoding="utf-8") if source_view.is_file() else ""
        if "return 22;" not in rendered or "cppjavac$lambda" not in rendered or '"中文🌱\\n"' not in rendered:
            missing.append("Java source view preserves lowered code and Unicode")
        rebuild = Path(directory) / "rebuild"
        rebuild.mkdir()
        java_files = []
        for view in output.glob("*.sast.java"):
            source_name = view.name.removesuffix(".sast.java").replace("-", "$")
            source_path = rebuild / (source_name + ".java")
            source_path.write_bytes(view.read_bytes())
            java_files.append(source_path)
        compiled_view = run(javac, "-Xlint:-options", "-encoding", "UTF-8", "--release", "8", "-d", rebuild, *java_files)
        runtime_diagnostics = ""
        if compiled_view.returncode:
            missing.append("javac accepts the Java source view")
        else:
            ran_view = run(javac.with_stem("java"), "-cp", rebuild, "lowering.Test")
            if ran_view.returncode or ran_view.stdout.splitlines() != ["x=null", "true"]:
                missing.append("the Java source view preserves append(Object) for char[] concatenation")
                runtime_diagnostics = ran_view.stdout + ran_view.stderr
        suppressed = Path(directory) / "suppressed"
        no_output = run(compiler, "--inspect", "--no-output", "-o", suppressed, path, env=env)
        if (no_output.returncode or (suppressed / "Test.sast").exists()
                or (suppressed / "Test.sast.java").exists() or "CompilationUnit @" in no_output.stdout):
            missing.append("--no-output suppresses both outputs")
        if actual.returncode or missing or any(word in tree for word in forbidden):
            failures.append((name, actual.stdout + actual.stderr + tree + other_tree + rendered,
                             "Missing expectations: " + ", ".join(missing) + "\n" + compiled_view.stderr + runtime_diagnostics))
        print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

        name = "verified-class-output"
        classes = Path(directory) / "classes"
        compiled = run(compiler, "--compile", "-o", classes, path, extra, env=env)
        ran = run(javac.with_stem("java"), "-Xverify:all", "-cp", classes, "lowering.Test")
        if compiled.returncode or ran.returncode or ran.stdout.splitlines() != ["x=null", "true"]:
            failures.append((name, compiled.stdout + compiled.stderr + ran.stdout + ran.stderr, "x=null\ntrue"))
        print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        descriptor = root / "module-info.java"
        descriptor.write_text("module sample.backend { exports demo; }", encoding="utf-8")
        source = root / "Main.java"
        source.write_text("""package demo;
import java.lang.annotation.*;
@Retention(RetentionPolicy.RUNTIME) @interface Mark { int value() default 7; }
@Mark public class Main {
    static int count;
    static Number first(java.util.List<? extends Number> values) { return values.get(0); }
    static class Resource implements AutoCloseable {
        public void close() { throw new IllegalStateException("close"); }
    }
    static int suppressed() {
        try (Resource resource = new Resource()) {
            throw new IllegalArgumentException("body");
        } catch (IllegalArgumentException expected) {
            return expected.getSuppressed().length;
        }
    }
    static int test() {
        int initialized;
        if (1 < 2) initialized = 4;
        outer: for (int i = 0; i < 5; i++) {
            try {
                synchronized (Main.class) {
                    switch (i) {
                        case 0: continue outer;
                        case 1: throw new IllegalArgumentException();
                        default: return initialized;
                    }
                }
            } catch (IllegalArgumentException | IllegalStateException expected) {
                count += 10;
            } finally {
                count++;
            }
        }
        return -1;
    }
    public static void main(String[] args) {
        System.out.println(test());
        System.out.println(count);
        System.out.println(Main.class.getAnnotation(Mark.class).value());
        System.out.println(first(java.util.Arrays.asList(9)));
        System.out.println(suppressed());
    }
}
""", encoding="utf-8")
        name = "verified-module-output"
        classes = root / "classes"
        compiled = run(compiler, "--compile", "--source", "9", "--target", "9", "-o", classes,
                       descriptor, source, env=env)
        ran = run(javac.with_stem("java"), "-Xverify:all", "--module-path", classes, "-m", "sample.backend/demo.Main")
        if compiled.returncode or ran.returncode or ran.stdout.splitlines() != ["4", "13", "7", "9", "1"]:
            failures.append((name, compiled.stdout + compiled.stderr + ran.stdout + ran.stderr, "4\n13\n7\n9\n1"))
        print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

    with tempfile.TemporaryDirectory() as directory:
        name = "verified-type-use-annotations"
        root = Path(directory)
        source = Path(__file__).with_name("TypeUseAnnotations.java")
        java = javac.with_stem("java")
        actual = run(compiler, "--compile", "--generate-debug:none", "-o", root / "actual", source, env=env)
        reference = run(javac, "-Xlint:-options", "--release", "8", "-d", root / "reference", source)
        actual_run = run(java, "-Xverify:all", "-cp", root / "actual", "TypeUseAnnotations")
        reference_run = run(java, "-Xverify:all", "-cp", root / "reference", "TypeUseAnnotations")
        dump = run(javac.with_stem("javap"), "-p", "-v", "-classpath", root / "actual", "TypeUseAnnotations")
        markers = ("RuntimeVisibleTypeAnnotations", "RuntimeInvisibleTypeAnnotations", "WILDCARD",
                   "LOCAL_VARIABLE", "RESOURCE_VARIABLE", "EXCEPTION_PARAMETER", "CAST, offset=",
                   "INSTANCEOF, offset=", "NEW, offset=", "METHOD_INVOCATION_TYPE_ARGUMENT",
                   "CONSTRUCTOR_INVOCATION_TYPE_ARGUMENT",
                   "CONSTRUCTOR_REFERENCE, offset=", "METHOD_REFERENCE, offset=", "METHOD_REFERENCE_TYPE_ARGUMENT")
        missing = [marker for marker in markers if marker not in dump.stdout]
        if (actual.returncode or reference.returncode or actual_run.returncode or reference_run.returncode
                or actual_run.stdout != reference_run.stdout or dump.returncode or missing
                or "SourceOnly" in dump.stdout or "InvokeDynamic" in dump.stdout):
            failures.append((name, actual.stdout + actual.stderr + actual_run.stdout + actual_run.stderr +
                             dump.stderr + "\nMissing attributes or targets: " + ", ".join(missing),
                             reference.stderr + reference_run.stdout + reference_run.stderr))
        print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

    access_cases = (
        ("public-through-package-private-owner", "int f(Public p){return p.value+p.read();}", True),
        ("protected-type-and-subtype-receiver", "int f(Test p){return p.guard;} Node n;", True),
        ("protected-base-receiver", "int f(Public p){return p.guard;}", False),
        ("protected-receiver-with-subclass-bound", "<T extends Test> int f(T p){return p.guard;}", True),
        ("protected-receiver-with-base-bound", "<T extends Public> int f(T p){return p.guard;}", False),
        ("protected-method-reference-with-subclass-qualifier", "java.util.function.ToIntFunction<Test> f=Test::guarded;", True),
        ("protected-method-reference-with-base-qualifier", "java.util.function.ToIntFunction<Test> f=Public::guarded;", False),
        ("implicit-public-interface-member-constructor", "Object f(){return new Public.Api.Builder();}", True),
        ("protected-implicit-super-constructor", "Test(){}", True),
        ("protected-direct-constructor", "Public f(){return new Public();}", False),
    )
    with tempfile.TemporaryDirectory() as directory:
        base = Path(directory) / "Public.java"
        child = Path(directory) / "Test.java"
        base.write_text("package p; class Hidden { public int value; public int read(){return value;} } "
                        "public class Public extends Hidden { protected Public(){} protected int guard; "
                        "public interface Api {class Builder {}} "
                        "protected int guarded(){return guard;} protected static class Node {} }",
                        encoding="utf-8")
        for name, body, success in access_cases:
            child.write_text("package q; import p.Public; class Test extends Public { " + body + " }", encoding="utf-8")
            actual = run(compiler, "--inspect", "--no-output", base, child, env=env)
            reference = run(javac, "-Xlint:-options", "--release", "8", base, child)
            output = actual.stdout + actual.stderr
            failed = (actual.returncode == 0) != success or (reference.returncode == 0) != success
            if failed or (not success and "not accessible" not in output):
                failures.append((name, output, reference.stderr))
            print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

    module_cases = (
        ("module-direct-read-and-export", "requires lib;", "exports api;", "", "import api.Api;", None),
        ("module-unreadable-provider", "", "exports api;", "", "import api.Api;", "does not read module 'lib'"),
        ("module-private-package", "requires lib;", "", "", "import api.Api;", "not exported by module 'lib'"),
        ("module-qualified-export-to-client", "requires lib;", "exports api to app;", "", "import api.Api;", None),
        ("module-qualified-export-to-different-client", "requires lib;", "exports api to middle;", "", "import api.Api;", "not exported by module 'lib'"),
        ("module-opens-does-not-export", "requires lib;", "opens api;", "", "import api.*;", "not exported by module 'lib'"),
        ("module-transitive-read", "requires middle;", "exports api;", "requires transitive lib;", "import api.Api;", None),
        ("module-nontransitive-read", "requires middle;", "exports api;", "requires lib;", "import api.Api;", "does not read module 'lib'"),
        ("module-static-read", "requires static lib;", "exports api;", "", "import api.Api;", None),
        ("module-system-requires", "requires java.sql;", "exports api;", "", "import java.sql.Date;", None),
        ("module-java-base-internal-package", "", "exports api;", "", "import jdk.internal.misc.Unsafe;", "not exported by module 'java.base'"),
        ("module-missing-requirement", "requires absent.module; requires lib;", "exports api;", "", "import api.Api;", "could not be found"),
        ("module-qualified-field-access", "requires lib;", "", "", "", "not exported by module 'lib'"),
        ("module-dependency-cycle", "requires lib;", "exports api; requires app;", "", "import api.Api;", "cyclic module dependency"),
        ("module-rejects-duplicate-requires", "requires lib; requires lib;", "", "", "", "duplicate module directive"),
        ("module-rejects-duplicate-exports", "exports client; exports client;", "", "", "", "duplicate module directive"),
        ("module-rejects-duplicate-export-target", "exports client to lib, lib;", "", "", "", "duplicate module directive"),
        ("module-rejects-duplicate-opens", "opens client; opens client;", "", "", "", "duplicate module directive"),
        ("module-allows-opens-for-absent-package", "opens absent;", "", "", "", None),
    )
    for name, app, lib, middle, imports, diagnostic in module_cases:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "src"
            body = ""
            if name == "module-qualified-field-access":
                body = "int x = api.Api.value;"
            paths = {
                "app/module-info.java": f"module app {{ {app} }}",
                "app/client/Test.java": f"package client; {imports} public class Test {{{body}}}",
                "lib/module-info.java": f"module lib {{ {lib} }}",
                "lib/api/Api.java": "package api; public class Api { public static int value; }",
                "middle/module-info.java": f"module middle {{ {middle} }}",
            }
            files = []
            for relative, content in paths.items():
                file = source / relative
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text(content, encoding="utf-8")
                files.append(file)
            actual = run(compiler, "--inspect", "--no-output", "--source", "9", *files, env=env)
            reference = run(javac, "--release", "9", "--module-source-path", source, "-d", root / "classes", *files)
            output = actual.stdout + actual.stderr
            success = diagnostic is None
            failed = (actual.returncode == 0) != success or (reference.returncode == 0) != success
            if failed or (diagnostic and diagnostic not in output):
                failures.append((name, output, reference.stderr))
            print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

    service_cases = (
        ("module-services-constructor", "module app { uses java.lang.Runnable; provides java.lang.Runnable with service.Provider; }",
         "public class Provider implements Runnable { public void run(){} }", None),
        ("module-services-factory", "module app { provides java.lang.Runnable with service.Provider; }",
         "public class Provider { public static Runnable provider(){return ()->{};} }", None),
        ("module-services-static-member-provider", "module app { provides java.lang.Runnable with service.Provider.Nested; }",
         "public class Provider { public static class Nested implements Runnable { public void run(){} } }", None),
        ("module-services-uses-missing-type", "module app { uses missing.Service; }",
         "public class Provider {}", "cannot resolve"),
        ("module-services-provides-missing-type", "module app { provides missing.Service with service.Provider; }",
         "public class Provider {}", "cannot resolve"),
        ("module-services-provides-missing-provider", "module app { provides java.lang.Runnable with missing.Provider; }",
         "public class Provider {}", "cannot resolve"),
        ("module-services-rejects-nonsubtype", "module app { provides java.lang.Runnable with service.Provider; }",
         "public class Provider {}", "not a valid provider"),
        ("module-services-rejects-private-constructor", "module app { provides java.lang.Runnable with service.Provider; }",
         "public class Provider implements Runnable { private Provider(){} public void run(){} }", "not a valid provider"),
        ("module-services-rejects-factory-with-wrong-return", "module app { provides java.lang.Runnable with service.Provider; }",
         "public class Provider { public static Object provider(){return null;} }", "not a valid provider"),
        ("module-services-rejects-provider-in-another-module", "module app { provides java.lang.Runnable with java.lang.Thread; }",
         "public class Provider {}", "not a valid provider"),
        ("module-services-rejects-duplicate-uses", "module app { uses java.lang.Runnable; uses java.lang.Runnable; }",
         "public class Provider {}", "duplicate module directive"),
        ("module-services-rejects-duplicate-provider", "module app { provides java.lang.Runnable with service.Provider, service.Provider; }",
         "public class Provider implements Runnable { public void run(){} }", "duplicate module directive"),
        ("module-services-rejects-enum-service", "module app { uses service.Provider; }",
         "public enum Provider { INSTANCE }", "cannot be used as a module service type"),
        ("open-module-rejects-opens", "open module app { opens service; }",
         "public class Provider {}", "opens in an open module"),
    )
    for name, module, body, diagnostic in service_cases:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            descriptor = root / "module-info.java"
            provider = root / "Provider.java"
            descriptor.write_text(module, encoding="utf-8")
            provider.write_text("package service; " + body, encoding="utf-8")
            actual = run(compiler, "--inspect", "--no-output", "--source", "9", descriptor, provider, env=env)
            reference = run(javac, "--release", "9", "-d", root / "classes", descriptor, provider)
            output = actual.stdout + actual.stderr
            success = diagnostic is None
            failed = (actual.returncode == 0) != success or (reference.returncode == 0) != success
            if failed or (diagnostic and diagnostic not in output):
                failures.append((name, output, reference.stderr))
            print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

    path_cases = (
        ("module-path-exploded-module", False, False, "requires lib;", "exports api;", None),
        ("module-path-directory-of-modular-jars", True, False, "requires lib;", "exports api;", None),
        ("module-path-qualified-export", True, False, "requires lib;", "exports api to app;", None),
        ("module-path-private-package", True, False, "requires lib;", "", "not exported by module 'lib'"),
        ("class-path-is-not-module-path", True, False, "requires lib;", "exports api;", "could not be found"),
        ("module-path-split-exported-package", True, True, "requires lib; requires other;", "exports api;", "sees package 'api' in both"),
        ("module-path-split-unexported-package", True, True, "requires lib; requires other;", "", None),
        ("module-path-split-package-in-client", False, False, "requires lib;", "exports api;", "sees package 'api' in both"),
    )
    for name, use_jar, use_other, requires, exports, diagnostic in path_cases:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            modules = root / "modules"
            modules.mkdir()
            for module, package_exports, cls in (
                ("lib", exports, "Api"), ("other", "exports api;", "Other")
            ):
                if module == "other" and not use_other:
                    continue
                descriptor = root / module / "module-info.java"
                descriptor.parent.mkdir()
                descriptor.write_text(f"module {module} {{ {package_exports} }}", encoding="utf-8")
                api = descriptor.with_name(cls + ".java")
                api.write_text(f"package api; public class {cls} {{}}", encoding="utf-8")
                classes = modules / module
                if use_jar:
                    classes = root / (module + "-classes")
                compiled = run(javac, "--release", "9", "-d", classes, descriptor, api)
                if compiled.returncode:
                    raise RuntimeError(compiled.stderr)
                if use_jar:
                    with zipfile.ZipFile(modules / (module + ".jar"), "w", zipfile.ZIP_DEFLATED) as archive:
                        for file in classes.rglob("*.class"):
                            archive.write(file, file.relative_to(classes).as_posix())

            descriptor = root / "module-info.java"
            descriptor.write_text(f"module app {{ {requires} }}", encoding="utf-8")
            client = root / "Test.java"
            client_source = "package client; public class Test { api.Api field; }"
            if name == "module-path-split-unexported-package":
                client_source = "package client; public class Test { api.Other field; }"
            elif name == "module-path-split-package-in-client":
                client_source = "package api; public class Test {}"
            client.write_text(client_source, encoding="utf-8")
            option = "--module-path"
            path = modules
            if name == "class-path-is-not-module-path":
                option = "--class-path"
                path = modules / "lib.jar"
            actual = run(compiler, "--inspect", "--no-output", "--source", "9", option, path, descriptor, client, env=env)
            reference = run(javac, "--release", "9", "-d", root / "output", option, path, descriptor, client)
            accepted = diagnostic is None
            output = actual.stdout + actual.stderr
            failed = ((actual.returncode == 0) != accepted or (reference.returncode == 0) != accepted
                      or (diagnostic and diagnostic not in output))
            if failed:
                failures.append((name, output, reference.stderr))
            print(f"{'FAIL' if failed else 'PASS'} {name}")

    name = "module-path-isolates-same-binary-name-in-disjoint-graphs"
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        modules = root / "modules"
        source = root / "src"
        files = []
        for module, client, result_type, value in (
            ("first", "left", "int", "1"), ("second", "right", "String", '"x"')
        ):
            provider = root / module
            provider.mkdir()
            descriptor = provider / "module-info.java"
            descriptor.write_text(f"module {module} {{ exports api; }}", encoding="utf-8")
            api = provider / "Api.java"
            api.write_text(f"package api; public class Api {{public {result_type} value(){{return {value};}}}}",
                           encoding="utf-8")
            compiled = run(javac, "--release", "9", "-d", modules / module, descriptor, api)
            if compiled.returncode:
                raise RuntimeError(compiled.stderr)
            client_dir = source / client
            client_dir.mkdir(parents=True)
            client_descriptor = client_dir / "module-info.java"
            client_descriptor.write_text(f"module {client} {{ requires {module}; }}", encoding="utf-8")
            program = client_dir / "Test.java"
            program.write_text(f"package {client}; import api.*; class Test {{{result_type} test(){{return new Api().value();}}}}",
                               encoding="utf-8")
            files.extend((client_descriptor, program))
        actual = run(compiler, "--inspect", "--no-output", "--source", "9", "--module-path", modules, *files, env=env)
        reference = run(javac, "--release", "9", "-p", modules, "--module-source-path", source,
                        "-d", root / "classes", *files)
        failed = actual.returncode != 0 or reference.returncode != 0
        if failed:
            failures.append((name, actual.stdout + actual.stderr, reference.stderr))
        print(f"{'FAIL' if failed else 'PASS'} {name}")

    jar_cases = (
        ("automatic-module-filename", "demo-tools-1.2.jar", "", "demo.tools", None, True),
        ("automatic-module-manifest", "fallback.jar", "Automatic-Module-Name: demo.tools\r\n", "demo.tools", None, True),
        ("automatic-module-manifest-precedes-filename", "fallback.jar", "Automatic-Module-Name: demo.tools\r\n", "fallback", None, False),
        ("automatic-module-folded-manifest", "fallback.jar", "Automatic-Module-Name: demo.\r\n tools\r\n", "demo.tools", None, True),
        ("multi-release-version-only-descriptor", "fallback.jar", "mUlTi-ReLeAsE: TrUe\r\n", "demo.tools", 9, True),
        ("multi-release-ignores-versioned-descriptor-without-header", "fallback.jar", "", "fallback", 9, True),
        ("multi-release-ignores-versioned-descriptor-with-false-header", "fallback.jar", "Multi-Release: false\r\n", "demo.tools", 9, False),
        ("multi-release-ignores-descriptor-newer-than-source", "fallback.jar", "Multi-Release: true\r\n", "fallback", 10, True),
    )
    for name, filename, manifest, module, version, accepted in jar_cases:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            provider = root / "provider"
            provider.mkdir()
            declaration = provider / "module-info.java"
            declaration.write_text("module demo.tools { exports api; }", encoding="utf-8")
            api = provider / "Api.java"
            api.write_text("package api; public class Api {}", encoding="utf-8")
            classes = root / "library"
            compiled = run(javac, "--release", "9", "-d", classes, declaration, api)
            if compiled.returncode:
                raise RuntimeError(compiled.stderr)
            jar = root / filename
            with zipfile.ZipFile(jar, "w", zipfile.ZIP_DEFLATED) as archive:
                archive.writestr("META-INF/MANIFEST.MF", "Manifest-Version: 1.0\r\n" + manifest + "\r\n")
                archive.write(classes / "api/Api.class", "api/Api.class")
                if version:
                    archive.write(classes / "module-info.class", f"META-INF/versions/{version}/module-info.class")
            descriptor = root / "module-info.java"
            descriptor.write_text(f"module app {{ requires {module}; }}", encoding="utf-8")
            program = root / "Test.java"
            program.write_text("package client; class Test { api.Api field; }", encoding="utf-8")
            actual = run(compiler, "--inspect", "--no-output", "--source", "9", "--module-path", jar, descriptor, program, env=env)
            reference = run(javac, "--release", "9", "--module-path", jar, "-d", root / "classes", descriptor, program)
            output = actual.stdout + actual.stderr
            failed = ((actual.returncode == 0) != accepted or (reference.returncode == 0) != accepted
                      or (not accepted and "could not be found" not in output))
            if failed:
                failures.append((name, output, reference.stderr))
            print(f"{'FAIL' if failed else 'PASS'} {name}")

    name = "automatic-module-reads-other-automatic-module"
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        modules = []
        for jar_name, package in (("auto-one.jar", "one"), ("auto-two.jar", "two")):
            library = root / "Api.java"
            library.write_text(f"package {package}; public class Api {{}}", encoding="utf-8")
            classes = root / package
            compiled = run(javac, "--release", "9", "-d", classes, library)
            if compiled.returncode:
                raise RuntimeError(compiled.stderr)
            jar = root / jar_name
            with zipfile.ZipFile(jar, "w", zipfile.ZIP_DEFLATED) as archive:
                archive.write(classes / package / "Api.class", f"{package}/Api.class")
            modules.append(str(jar))
        descriptor = root / "module-info.java"
        descriptor.write_text("module app { requires auto.one; }", encoding="utf-8")
        program = root / "Test.java"
        program.write_text("package client; class Test { one.Api a; two.Api b; }", encoding="utf-8")
        module_path = os.pathsep.join(modules)
        actual = run(compiler, "--inspect", "--no-output", "--source", "9", "--module-path", module_path, descriptor, program, env=env)
        reference = run(javac, "--release", "9", "--module-path", module_path, "-d", root / "out", descriptor, program)
        failed = actual.returncode != 0 or reference.returncode != 0
        if failed:
            failures.append((name, actual.stdout + actual.stderr, reference.stderr))
        print(f"{'FAIL' if failed else 'PASS'} {name}")

    for name, output, reference in failures:
        print(f"\n{name}\ncppjavac:\n{output}\nreference:\n{reference}")
    total = (len(CASES) + 10 + len(release_cases) + len(extension_cases) + len(public_type_cases)
             + len(default_parameter_cases) + len(goto_cases)
             + len(recovery_actions) + len(access_cases) + len(module_cases)
             + len(service_cases) + len(path_cases) + len(jar_cases))
    print(f"{total - len(failures)}/{total} passed")
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
