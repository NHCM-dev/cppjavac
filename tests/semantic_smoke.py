"""Exercise the semantic stage through the CLI and compare acceptance with JDK javac."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

CASES = [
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
        "jmods",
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
        name, source, diagnostics = case
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "Test.java"
            path.write_text(source, encoding="utf-8")
            actual = run(compiler, "--inspect", path, env=env)
            reference = run(javac, "-Xlint:-options", "-encoding", "UTF-8", "--release", "8", path)
        output = actual.stdout + actual.stderr
        if ((actual.returncode == 0) != (reference.returncode == 0)
                or (actual.returncode == 0) == bool(diagnostics)
                or any(message not in output for message in diagnostics)):
            return name, (name, output, reference.stderr)
        return name, None

    failures = []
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
            ("multifile-inspect", ["--inspect"]),
            ("compile-no-output", ["--compile", "--no-output"]),
        ):
            actual = run(compiler, *action, child, base, env=env)
            if actual.returncode or list(root.glob("*.class")):
                failures.append((name, actual.stdout + actual.stderr, ""))
            print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

        corrupt = root / "Broken.class"
        corrupt.write_bytes(b"bad")
        child.write_text("class Child { Broken field; }", encoding="utf-8")
        actual = run(compiler, "--inspect", "-cp", root, child, env=env)
        output = actual.stdout + actual.stderr
        if not actual.returncode or "Broken.class" not in output or "byte" not in output:
            failures.append(("corrupt-classpath", output, ""))
        print(f"{'FAIL' if failures and failures[-1][0] == 'corrupt-classpath' else 'PASS'} corrupt-classpath")

    access_cases = (
        ("public-through-package-private-owner", "int f(Public p){return p.value+p.read();}", True),
        ("protected-type-and-subtype-receiver", "int f(Test p){return p.guard;} Node n;", True),
        ("protected-base-receiver", "int f(Public p){return p.guard;}", False),
        ("protected-receiver-with-subclass-bound", "<T extends Test> int f(T p){return p.guard;}", True),
        ("protected-receiver-with-base-bound", "<T extends Public> int f(T p){return p.guard;}", False),
        ("protected-method-reference-with-subclass-qualifier", "java.util.function.ToIntFunction<Test> f=Test::guarded;", True),
        ("protected-method-reference-with-base-qualifier", "java.util.function.ToIntFunction<Test> f=Public::guarded;", False),
        ("protected-implicit-super-constructor", "Test(){}", True),
        ("protected-direct-constructor", "Public f(){return new Public();}", False),
    )
    with tempfile.TemporaryDirectory() as directory:
        base = Path(directory) / "Public.java"
        child = Path(directory) / "Test.java"
        base.write_text("package p; class Hidden { public int value; public int read(){return value;} } "
                        "public class Public extends Hidden { protected Public(){} protected int guard; "
                        "protected int guarded(){return guard;} protected static class Node {} }",
                        encoding="utf-8")
        for name, body, success in access_cases:
            child.write_text("package q; import p.Public; class Test extends Public { " + body + " }", encoding="utf-8")
            actual = run(compiler, "--inspect", base, child, env=env)
            reference = run(javac, "-Xlint:-options", "--release", "8", base, child)
            output = actual.stdout + actual.stderr
            failed = (actual.returncode == 0) != success or (reference.returncode == 0) != success
            if failed or (not success and "not accessible" not in output):
                failures.append((name, output, reference.stderr))
            print(f"{'FAIL' if failures and failures[-1][0] == name else 'PASS'} {name}")

    for name, output, reference in failures:
        print(f"\n{name}\ncppjavac:\n{output}\nreference:\n{reference}")
    total = len(CASES) + 3 + len(access_cases)
    print(f"{total - len(failures)}/{total} passed")
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
