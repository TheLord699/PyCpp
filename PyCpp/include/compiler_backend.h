#ifndef COMPILER_BACKEND_H
#define COMPILER_BACKEND_H

#include <functional>
#include <string>
#include <vector>

// The C++ compiler used to build the C++ that PyCPP generates.
enum class CompilerKind {
    Auto, // pick a sensible default for the current platform
    Gcc,  // g++ (GCC, or MinGW on Windows)
    Msvc, // cl.exe from Visual Studio (Windows only)
    Clang // clang++ (macOS and other supported platforms)
};

// Everything a backend needs to turn generated .cpp files into an executable.
struct CompileRequest {
    std::vector<std::string> cppFiles; // generated implementation files (all modules)
    std::string exeFile;               // output executable path
    std::string includeDir;            // directory holding the generated headers
    std::string linkerFlags;
    bool optimize = false;         // -O2 / /O2 (used by --build)
};

// One translation unit of an incremental build.
struct BuildUnit {
    std::string cppFile;     // generated implementation file
    std::string objFile;     // object file it compiles to (may be reused from the cache)
    bool compile = true;     // false: objFile is up to date
};

// An incremental, parallel build: compile the units that need it, then link everything.
struct BuildRequest {
    std::vector<BuildUnit> units;
    std::string exeFile;
    std::string includeDir;
    std::string linkerFlags;
    bool optimize = false;
    unsigned jobs = 1;       // compiler processes run at the same time (g++/clang++)
    std::string pch;         // precompiled runtime (see pchArgument); empty: none
    bool debug = false;      // debug information for a debugger (-g / /Z7 + /DEBUG)
};

class CompilerBackend {
public:
    // Accepts "gcc", "g++", "clang", "clang++", "msvc", "cl" or "auto" (case-insensitive).
    // Returns false and leaves `out` untouched for anything else.
    static bool parseKind(const std::string& name, CompilerKind& out);

    // Auto -> MSVC on Windows, Clang on macOS, GCC elsewhere.
    static CompilerKind resolve(CompilerKind requested);

    static std::string displayName(CompilerKind kind);

    // Extension of the executable the compiler produces ("" or ".exe").
    static std::string exeExtension(CompilerKind kind);

    // Pure functions: build the text that would be executed. Kept free of side
    // effects so they can be unit-tested on any platform.
    static std::string buildCompileCommand(CompilerKind kind, const CompileRequest& request);
    static std::string buildMsvcBatch(const CompileRequest& request);

    // Is the compiler usable right now? On failure `reason` explains why.
    static bool isAvailable(CompilerKind kind, std::string& reason);

    // Compile the request. Compiler diagnostics are passed to `onOutput` line by
    // line. Returns true when an executable was produced.
    static bool compile(CompilerKind kind, const CompileRequest& request, bool verbose,
        const std::function<void(const std::string&)>& onOutput);

    // Commands of an incremental build (pure, for tests and --verbose). `pch` is the
    // value returned by pchArgument(), or empty to compile without a precompiled header.
    static std::string buildObjectCommand(CompilerKind kind, const std::string& cppFile, const std::string& objFile,
        const std::string& includeDir, bool optimize, const std::string& pch = "", bool debug = false);

    // ---- precompiled runtime header (g++ and clang++; MSVC builds without one) ----
    static bool supportsPch(CompilerKind kind);
    // File name of the precompiled form of `header` ("pycpp_runtime.h.gch" / ".pch").
    static std::string pchFileName(CompilerKind kind, const std::string& header);
    // Command that precompiles `header` into `output` with the flags of an object build.
    static std::string buildPchCommand(CompilerKind kind, const std::string& header,
        const std::string& output, bool optimize, bool debug = false);
    // What buildObjectCommand needs to use a precompiled `header`: g++ finds <header>.gch
    // next to a force-included header; clang++ is given the .pch file itself.
    static std::string pchArgument(CompilerKind kind, const std::string& header);
    // First line of `<compiler> --version` ("" if it cannot be run); part of the cache key,
    // since a precompiled header only works with the compiler that built it.
    static std::string versionText(CompilerKind kind);
    // Run a command, collecting its output; returns its exit code (-1: could not start).
    static int runCapture(const std::string& command, std::vector<std::string>& output);
    // Run a command attached to this terminal (a debugger); returns its exit code.
    static int runInteractive(const std::string& command);
    // `path` quoted for this platform's shell.
    static std::string quote(const std::string& path);
    static std::string buildLinkCommand(CompilerKind kind, const std::vector<std::string>& objFiles,
        const std::string& exeFile, const std::string& linkerFlags, bool debug = false);
    static std::string objectExtension(CompilerKind kind);   // ".o" or ".obj"

    // Linker arguments for `link` entries: "m" -> -lm (m.lib for MSVC), "framework:Cocoa"
    // -> -framework Cocoa, a path to a library file is passed as it is.
    static std::string libraryArguments(CompilerKind kind, const std::vector<std::string>& libraries);

    // Compile the units that need it (in parallel) and link. `onOutput` receives the
    // compiler's output, kept together per unit. `compiled` reports, per unit, whether
    // a fresh object file was produced. Returns true when the executable was produced.
    static bool build(CompilerKind kind, const BuildRequest& request, bool verbose,
        const std::function<void(const std::string&)>& onOutput, std::vector<bool>& compiled);

    // Run a finished executable, passing its output to `onOutput` line by line.
    // Returns the program's exit code, or -1 if it could not be started.
    static int run(const std::string& exeFile,
        const std::function<void(const std::string&)>& onOutput);
};

#endif // COMPILER_BACKEND_H
