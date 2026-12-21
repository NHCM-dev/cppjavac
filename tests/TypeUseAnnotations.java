import java.lang.annotation.*;
import java.lang.reflect.*;
import java.util.List;
import java.util.function.*;

@Target(ElementType.TYPE_USE) @Retention(RetentionPolicy.RUNTIME) @Repeatable(Marks.class)
@interface Mark { int value(); }
@Target(ElementType.TYPE_USE) @Retention(RetentionPolicy.RUNTIME) @interface Marks { Mark[] value(); }
@Target(ElementType.TYPE_USE) @Retention(RetentionPolicy.CLASS) @interface Invisible {}
@Target(ElementType.TYPE_USE) @Retention(RetentionPolicy.SOURCE) @interface SourceOnly {}
@Target({ElementType.TYPE_USE, ElementType.FIELD}) @Retention(RetentionPolicy.RUNTIME) @interface Both {}
@Target(ElementType.TYPE_PARAMETER) @Retention(RetentionPolicy.RUNTIME) @interface Param {}
@Target(ElementType.TYPE_USE) @Retention(RetentionPolicy.SOURCE) @Repeatable(LongLived.class)
@interface ShortLived {}
@Target(ElementType.TYPE_USE) @Retention(RetentionPolicy.RUNTIME)
@interface LongLived { ShortLived[] value(); }

class Base<V> {}
interface Face<W> {}

public class TypeUseAnnotations<@Param T extends @Mark(1) Runnable>
    extends @Mark(2) Base<@Mark(3) String> implements @Mark(4) Face<@Mark(5) Integer> {
    @Both @Mark(6) @Mark(7) @Invisible @SourceOnly List<@Mark(8) ? extends @Mark(9) String @Mark(10) []> field @Mark(11) [];
    TypeUseAnnotations<T>.@Mark(12) Inner nested;
    @ShortLived @ShortLived String retained;
    class Inner { @Mark(13) Inner(@Mark(14) int value) {} }

    <@Param U extends @Mark(15) Object & @Mark(16) Runnable> @Mark(17) String @Mark(18) [] apply(
        @Mark(19) TypeUseAnnotations<T> this, @Mark(20) String @Mark(21) ... arguments
    ) @Mark(22) [] throws @Mark(23) Exception {
        return null;
    }

    static class Resource implements AutoCloseable { public void close() {} }
    static class Creator {
        <V> Creator(V value) {}
        Creator() { <@Mark(40) String>this(""); }
    }
    static <U> U id(U value) { return value; }
    static <U> String text() { return "text"; }
    static void varargs(String @Mark(41) [] @Mark(42) ... values) {}

    static void code(Object input, boolean flag) {
        @Mark(24) String value;
        if (flag) value = (@Mark(25) String) input;
        else value = new @Mark(26) String();
        Object array = new @Mark(27) String @Mark(28) [] { value };
        boolean isArray = array instanceof @Mark(29) String[];
        value = TypeUseAnnotations.<@Mark(30) String>id(value);
        try (@Mark(31) Resource resource = new Resource()) {
            if (isArray) throw new IllegalArgumentException();
        } catch (@Mark(32) IllegalArgumentException | @Mark(33) IllegalStateException expected) {}
        Supplier<String> construct = @Mark(34) String::new;
        Function<String, String> trim = @Mark(35) String::trim;
        Supplier<String> generic = TypeUseAnnotations::<@Mark(36) String>text;
        Object anonymous = new @Mark(37) Object() {};
        String prefix = "a";
        Function<String, String> lambda = (@Mark(38) String part) -> prefix + part;
        new <@Mark(39) String> Creator(lambda.apply("b"));
        if (!construct.get().isEmpty() || !trim.apply(" a ").equals("a") || !generic.get().equals("text"))
            throw new AssertionError();
        hasMark(anonymous.getClass().getAnnotatedSuperclass(), 37);
    }

    static void hasMark(AnnotatedType type, int expected) {
        if (type.getAnnotation(Mark.class).value() != expected) throw new AssertionError(type);
    }

    public static void main(String[] args) throws Exception {
        Class<?> type = TypeUseAnnotations.class;
        if (type.getTypeParameters()[0].getAnnotation(Param.class) == null) throw new AssertionError();
        hasMark(type.getTypeParameters()[0].getAnnotatedBounds()[0], 1);
        hasMark(type.getAnnotatedSuperclass(), 2);
        hasMark(((AnnotatedParameterizedType) type.getAnnotatedInterfaces()[0]).getAnnotatedActualTypeArguments()[0], 5);
        Field field = type.getDeclaredField("field");
        if (field.getAnnotation(Both.class) == null || field.getAnnotation(Marks.class) != null) throw new AssertionError();
        AnnotatedArrayType array = (AnnotatedArrayType) field.getAnnotatedType();
        AnnotatedParameterizedType list = (AnnotatedParameterizedType) array.getAnnotatedGenericComponentType();
        if (list.getAnnotation(Both.class) == null) throw new AssertionError();
        AnnotatedWildcardType wildcard = (AnnotatedWildcardType) list.getAnnotatedActualTypeArguments()[0];
        AnnotatedArrayType bound = (AnnotatedArrayType) wildcard.getAnnotatedUpperBounds()[0];
        hasMark(array, 11);
        Mark[] marks = list.getAnnotationsByType(Mark.class);
        if (marks.length != 2 || marks[0].value() != 6 || marks[1].value() != 7) throw new AssertionError();
        hasMark(wildcard, 8);
        hasMark(bound, 10);
        hasMark(bound.getAnnotatedGenericComponentType(), 9);
        hasMark(type.getDeclaredField("nested").getAnnotatedType(), 12);
        if (type.getDeclaredField("retained").getAnnotatedType().getAnnotation(LongLived.class).value().length != 2)
            throw new AssertionError();
        Method method = type.getDeclaredMethod("apply", String[].class);
        hasMark(method.getAnnotatedReceiverType(), 19);
        hasMark(method.getAnnotatedReturnType(), 22);
        hasMark(method.getAnnotatedParameterTypes()[0], 21);
        hasMark(method.getAnnotatedExceptionTypes()[0], 23);
        AnnotatedArrayType varargs = (AnnotatedArrayType) type.getDeclaredMethod("varargs", String[][].class)
            .getAnnotatedParameterTypes()[0];
        hasMark(varargs, 41);
        hasMark(varargs.getAnnotatedGenericComponentType(), 42);
        Constructor<?> ctor = Class.forName("TypeUseAnnotations$Inner").getDeclaredConstructors()[0];
        hasMark(ctor.getAnnotatedParameterTypes()[1], 14);
        code(" value ", true);
        System.out.println("type annotations ok");
    }
}
