"""Exercise cppjavac JAR output with Python zipfile, JDK jar and the Java launcher."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile


MANIFEST = "META-INF/MANIFEST.MF"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler", type=Path)
    parser.add_argument("javac", type=Path)
    args = parser.parse_args()
    compiler, javac = args.compiler.resolve(), args.javac.resolve()
    java = javac.with_name("java" + javac.suffix)
    jar = javac.with_name("jar" + javac.suffix)
    env = dict(os.environ, JAVA_HOME=str(javac.parent.parent))
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)

        def run(*cmd, fail=False):
            p = subprocess.run(list(map(str, cmd)), cwd=root, env=env, timeout=60,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            text = p.stdout.decode("utf-8", "replace")
            assert (p.returncode != 0) == fail, (cmd, text)
            return text.strip()

        def write(name, text):
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")

        def manifest(file):
            with zipfile.ZipFile(root / file) as archive:
                assert archive.namelist()[0] == MANIFEST
                assert archive.testzip() is None
                data = archive.read(MANIFEST)
                assert data.startswith(b"Manifest-Version: 1.0\r\n") and data.endswith(b"\r\n\r\n")
                assert all(len(line) <= 72 for line in data.split(b"\r\n"))
                return data.replace(b"\r\n ", b"").decode()

        write("src/App.java", """
            package sample;
            public class App {
                public static class Start {
                    public static void main(String... args) { System.out.println("started"); }
                }
            }
        """)
        write("src/Helper.java", "package sample; class Helper { static void main(String[] a) {} }")
        write("Other.java", 'public class Other { public static void main(String[] a) { System.out.println(2); } }')
        run(compiler, "src")
        assert "Main-Class: sample.App$Start" in manifest("out.jar")
        assert run(java, "-Xverify:all", "-jar", "out.jar") == "started"
        run(compiler, "-o", "dist", "-Jcompress", "0", "Other.java")
        with zipfile.ZipFile(root / "dist/out.jar") as archive:
            assert archive.getinfo("Other.class").compress_type == zipfile.ZIP_STORED
        assert not list(root.rglob("*.class"))
        log = run(compiler, "--jar=app.jar", "-v", "-o", "out", "src")
        for token in ("Detected Main-Class: sample.App$Start", "compression level 6", "Built JAR", "Saved 1 output"):
            assert token in log, log
        assert not list(root.rglob("*.class"))
        assert "Main-Class: sample.App$Start" in manifest("out/app.jar")
        assert run(java, "-Xverify:all", "-jar", "out/app.jar") == "started"
        assert "sample/App$Start.class" in run(jar, "tf", "out/app.jar")
        write("Start.java", "class Start { void main() {} }")
        run(compiler, "-j", "start.jar", "--source", "25", "Start.java")
        assert "Main-Class: Start" in manifest("start.jar")
        write("Native.java", "class Native { public static native int read(); }")
        run(compiler, "-j", "native.jar", "-h", "headers", "Native.java")
        assert (root / "headers/Native.h").is_file() and not list(root.rglob("*.class"))
        write("mod/module-info.java", "module demo { exports demo; }")
        write("mod/demo/Main.java", """
            package demo;
            public class Main {
                public static void main(String[] args) { System.out.println("module"); }
            }
        """)
        run(compiler, "-j", "mod.jar", "--release", "9", "mod")
        assert run(java, "--module-path", "mod.jar", "-m", "demo/demo.Main") == "module"
        run(compiler, "-j", "library.jar", "src/Helper.java")
        assert "Main-Class" not in manifest("library.jar")
        run(compiler, "-j", "many.jar", "src", "Other.java")
        assert "Main-Class" not in manifest("many.jar")
        run(compiler, "-j", "bare.jar", "-Jno-manifest", "src")
        with zipfile.ZipFile(root / "bare.jar") as archive:
            assert MANIFEST not in archive.namelist()
            assert archive.getinfo("sample/App.class").compress_type == zipfile.ZIP_DEFLATED

        long_value = "abc\u4e2d" * 42
        write("custom.mf", "\ufeffmain-class: Other\nX-Title: " + long_value
              + "\n end\nClass-Path: lib/\n\nName: sample/App.class\nX-Flag: true")
        run(compiler, "-j", "custom.jar", "-Jmanifest", "custom.mf", "src", "Other.java")
        assert run(java, "-jar", "custom.jar") == "2"
        custom = manifest("custom.jar")
        assert "X-Title: " + long_value + "end" in custom and "\r\n\r\nName: sample/App.class" in custom
        run(compiler, "-j", "override.jar", "-Jmain-class=sample.App$Start", "-Jmanifest", "custom.mf",
            "-Jmanifest-cp", os.pathsep.join(["a b.jar", "x.jar"]), "src", "Other.java")
        custom = manifest("override.jar")
        assert custom.lower().count("main-class:") == 1 and "Class-Path: lib/ a%20b.jar x.jar" in custom
        assert run(java, "-jar", "override.jar") == "started"

        write("res/sub/file.txt", "one")
        write("res/empty", "")
        write("notes.txt", "two")
        (root / "data.bin").write_bytes(bytes(range(256)))
        resources = ["-Jresource-path", "res", "-Jadd-resource", "data.bin", "bin/raw",
                     "-Jadd-resource", os.pathsep.join(["data.bin", "notes.txt"]), "assets/",
                     "-Jadd-resource", "res", "dest=src", "-Jadd-resource", "notes.txt"]
        for level in (0, 9):
            run(compiler, "-j", "res/packed.jar", "-Jcompress", str(level), *resources, "src")
            with zipfile.ZipFile(root / "res/packed.jar") as archive:
                assert archive.testzip() is None and "packed.jar" not in archive.namelist()
                assert archive.read("bin/raw") == archive.read("assets/data.bin") == bytes(range(256))
                assert archive.read("notes.txt") == archive.read("assets/notes.txt") == b"two"
                assert archive.read("empty") == b""
                assert archive.read("sub/file.txt") == archive.read("src/sub/file.txt") == b"one"
                if not level:
                    assert all(e.compress_type == zipfile.ZIP_STORED for e in archive.infolist())
            if not level:
                write("Reader.java", """
                    import java.io.*;
                    import java.util.jar.*;
                    class Reader {
                        public static void main(String[] args) throws Exception {
                            try (JarInputStream in = new JarInputStream(new FileInputStream(args[0]))) {
                                System.out.println(in.getManifest().getMainAttributes().getValue("Main-Class"));
                                while (in.getNextJarEntry() != null) in.readAllBytes();
                            }
                        }
                    }
                """)
                assert run(java, "Reader.java", "res/packed.jar") == "sample.App$Start"

        previous = (root / "res/packed.jar").read_bytes()
        run(compiler, "-j", "res/packed.jar", "-Jcompress=9", *resources, "src")
        assert (root / "res/packed.jar").read_bytes() == previous

        write("Dep.java", """
            package lib;
            public class Dep {
                public static void main(String[] ignored) {}
                public static int value() { return 123; }
            }
        """)
        write("Use.java", """
            public class Use {
                public static void main(String[] args) { System.out.println(lib.Dep.value()); }
            }
        """)
        run(javac, "--release", "8", "-d", "classes", "Dep.java")
        run(jar, "cf", "my dep.jar", "-C", "classes", ".")
        run(compiler, "-j", "thin.jar", "-cp", "my dep.jar", "-Jmanifest-cp", "my dep.jar", "Use.java")
        assert run(java, "-Xverify:all", "-jar", "thin.jar") == "123"
        with zipfile.ZipFile(root / "thin.jar") as archive:
            assert "lib/Dep.class" not in archive.namelist()
        service = "META-INF/services/test.Service"
        with zipfile.ZipFile(root / "my dep.jar", "a") as archive:
            archive.writestr(service, "test.First")
            archive.writestr("META-INF/KEY.RSA", "signature")
        with zipfile.ZipFile(root / "more.jar", "w") as archive:
            archive.writestr(MANIFEST, "Manifest-Version: 1.0\nMulti-Release: true\n\n")
            archive.writestr(service, "test.Second\n")
            archive.writestr("v.txt", "8")
            archive.writestr("META-INF/versions/9/v.txt", "9")
            archive.writestr("META-INF/versions/22/v.txt", "22")
        log = run(compiler, "-j", "fat.jar", "-v", "--release", "21", "-Jadd-dep",
                  os.pathsep.join(["my dep.jar", "more.jar"]), "Use.java")
        assert "Merging JAR dependency" in log
        (root / "my dep.jar").unlink()
        assert run(java, "-Xverify:all", "-jar", "fat.jar") == "123"
        with zipfile.ZipFile(root / "fat.jar") as archive:
            assert archive.read(service) == b"test.First\ntest.Second\n"
            assert "META-INF/KEY.RSA" not in archive.namelist()
            assert archive.read("v.txt") == b"9"
        run(compiler, "-j", "skipped.jar", "--no-output", "src")
        assert not (root / "skipped.jar").exists()
        write("bad.mf", "bad")
        write("broken.java", "class Broken {")
        write("keep.jar", "unchanged")
        for flags in (["-Jno-manifest", "-Jmain-class", "Other"], ["-Jcompress", "10"],
                      ["-Jresource-path", "missing"], ["-Jadd-resource", "data.bin", "../escape"],
                      ["-Jadd-resource", "data.bin", "sample/App.class"], ["-Jmanifest", "bad.mf"],
                      ["-Jadd-dep", "absent.jar"], ["broken.java"], ["-c"], ["-Jcompress", "1", "-Jcompress", "2"],
                      ["-Jadd-resource", "data.bin", "dest="], ["-Jadd-resource", "data.bin", MANIFEST]):
            run(compiler, "-j", "keep.jar", *flags, "src", fail=True)
            assert (root / "keep.jar").read_bytes() == b"unchanged"
        run(compiler, "-c", "-Jcompress", "3", "src", fail=True)
        run(compiler, "-j", "Other.java", "Other.java", fail=True)
        assert (root / "Other.java").read_text().startswith("public class Other")
        run(compiler, "-c", "-o", "loose", "Other.java")
        assert not (root / "loose/out.jar").exists()
        assert (root / "loose/Other.class").exists()
        assert not list((root / "src").rglob("*.class"))
    print("JAR smoke tests passed")


if __name__ == "__main__":
    main()
