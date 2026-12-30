# JAR output

With no action specified, cppjavac uses `--jar out.jar`. Use `-j` or `--jar` to choose a different
filename, or `-c` (`--compile`) to generate individual `.class` files.
The examples use the cppjavac executable named `javac`.

```sh
javac -v src
jar tf out.jar
java -jar out.jar
```

The compiler assembles classes in memory and writes a single archive. It leaves existing
loose class files alone. `-o dist` resolves a relative output name under `dist`.
An absolute output path works independently of `-o`. Use one invocation per named module.
`-h` still generates JNI headers separately. `--no-output` skips bytecode generation and packaging.

## CLI arguments

| Argument | Effect |
| --- | --- |
| `-j, --jar <file>` | Select JAR output and specify the archive filename. |
| `-Jmain-class <class>` | Set the binary name of the entry class, for example `demo.Main`. |
| `-Jmanifest <file>` | Read a UTF-8 manifest and merge its attributes with generated ones. |
| `-Jno-manifest` | Omit the manifest and disable entry point detection. |
| `-Jcompress <level>` | Use compression level 0 through 9. The default is 6. Level 0 stores entries uncompressed. |
| `-Jresource-path <paths>` | Add files and directory contents at the archive root. |
| `-Jadd-resource <paths> [dest]` | Place resources at a specific path inside the archive. |
| `-Jadd-dep <paths>` | Add JARs to the compiler classpath and merge their contents into the output. |
| `-Jmanifest-cp <paths>` | Append external runtime paths to the manifest's `Class-Path`. |
| `-v, --verbose` | Report class count, compression, entry point selection, manifest, resources, dependencies, size and elapsed time. |

The four path list options can be repeated. Separate paths with `;` on Windows or `:` on Linux
and macOS. Quote lists when required by the shell. Options taking a value also accept
`--jar=app.jar` and `-Jcompress=9`. All `-J` options work with the default action.
For example, `javac -o dist -Jcompress 9 src` creates `dist/out.jar`.

## Manifest and main class

By default the first entry is `META-INF/MANIFEST.MF` with `Manifest-Version: 1.0`.
The compiler selects `Main-Class` in this order.

1. Use `-Jmain-class` if specified.
2. Keep the `Main-Class` in the supplied manifest.
3. If exactly one compiled class declares a suitable main method, use its binary name.

The scan includes nested classes such as `demo.App$Start` and excludes dependency JARs.
It recognizes `public static void main(String[] args)` including the varargs form.
For Java 25 targets it also considers non-private no-argument and instance main methods.
An instance entry point requires a concrete class with a non-private no-argument constructor.
With zero or multiple candidates the generated manifest omits `Main-Class`.
Explicit names are written as given, so you can choose an entry point supplied by a dependency.

```sh
javac -j tools.jar -Jmain-class demo.Print -Jmanifest extra.mf src
javac -j library.jar -Jno-manifest src
```

A custom manifest can include additional attributes, continuation lines and named sections.
For example, this `extra.mf` supplies a version and an attribute for one class.

```text
Implementation-Version: 2.1

Name: demo/Print.class
X-Component: tools
```

The writer uses CRLF line endings and folds long lines at 72 bytes.
`-Jno-manifest` conflicts with `-Jmanifest`, `-Jmain-class` and `-Jmanifest-cp`.

## Resources

```sh
javac -j app.jar -Jresource-path resources -Jadd-resource logo.png images/ -Jadd-resource dev.ini app.ini src
```

This places `resources/ui/theme.css` at `ui/theme.css`, `logo.png` at `images/logo.png` and
`dev.ini` at `app.ini`. A directory contributes its contents recursively. A destination for a
directory or a list is a prefix. For one file a trailing slash keeps the original filename.
Without a destination a file uses its basename.

A following `.java` path or existing directory is treated as a source. Write
`-Jadd-resource logo.png dest=images/` to explicitly select a destination that would be ambiguous.
Use relative entry names without `..`. The output JAR itself is skipped during directory scans.
Supply the manifest through `-Jmanifest`.

## Dependencies

To ship one JAR, merge the dependency at compile time.

```sh
javac -j app.jar -Jadd-dep lib/util.jar src
java -jar app.jar
```

The compiler merges service provider files under `META-INF/services/` in input order.
It skips dependency manifests, signature files, archive indexes and module descriptors.
For multi-release dependencies it selects the highest applicable version for the source level.
Other duplicate entries cause an error. Packaging errors leave an existing output JAR untouched.

To keep the library external, supply the compile-time classpath and runtime reference separately.

```sh
javac -j app.jar -cp lib/util.jar -Jmanifest-cp lib/util.jar src
java -jar app.jar
```

Relative manifest paths resolve from the location of the output JAR. Use a trailing slash
for a directory. The compiler escapes spaces in paths and appends entries to any existing
`Class-Path` attribute. Keep the referenced files alongside the application when deploying it.
