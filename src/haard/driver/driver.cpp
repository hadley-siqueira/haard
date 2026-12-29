#include <haard/driver/driver.h>
#include <haard/ir/ir_printer.h>
#include <haard/backend/x86_64_writer.h>
#include <haard/lowering/ir_lowerer.h>
#include <iostream>
#include <stdexcept>

using namespace haard;

Driver::Driver() {
    program = "hdc";
    show_help = false;
    show_tokens = false;
    show_pretty_print = false;
    emit_cpp = false;
    emit_ir = false;
    emit_asm = false;
}

int Driver::run(int argc, char* argv[]) {
    if (!read_arguments(argc, argv)) {
        print_usage(std::cerr);
        return 2;
    }

    if (show_help) {
        print_usage(std::cout);
        return 0;
    }

    // the runtime alone, which its own tests assemble with programs written
    // by hand
    if (path.size() == 0 && !(runtime.size() > 0 && emit_asm)) {
        std::cerr << program << ": no input file\n";
        print_usage(std::cerr);
        return 2;
    }

    return compile();
}

// The nearest 'haard.pkg' at or above this file, and an empty string when
// there is none. Upward until the path stops changing, which is the root
std::string Driver::manifest_above(const std::string& file) {
    std::error_code failed;
    std::filesystem::path at =
        std::filesystem::weakly_canonical(std::filesystem::path(file), failed);

    if (failed) {
        at = std::filesystem::path(file);
    }

    at = at.parent_path();

    while (true) {
        std::filesystem::path here = at / "haard.pkg";

        if (std::filesystem::exists(here)) {
            return here.string();
        }

        std::filesystem::path above = at.parent_path();

        if (above == at || above.empty()) {
            return "";
        }

        at = above;
    }
}

bool Driver::read_arguments(int argc, char* argv[]) {
    if (argc > 0) {
        // the name it was called by, without the directory: 'hdc: ...' reads
        // better in front of every message than the whole path does
        std::string name = argv[0];
        auto slash = name.find_last_of('/');

        program = slash == std::string::npos ? name : name.substr(slash + 1);
    }

    for (int i = 1; i < argc; ++i) {
        std::string argument = argv[i];

        if (argument == "-h" || argument == "--help") {
            show_help = true;
        } else if (argument == "--tokens") {
            show_tokens = true;
        } else if (argument == "--emit-cpp") {
            emit_cpp = true;
        } else if (argument == "--emit-ir") {
            emit_ir = true;
        } else if (argument == "--emit-asm") {
            emit_asm = true;
        } else if (argument == "--pretty-print") {
            show_pretty_print = true;
        } else if (argument == "--pkg") {
            if (i + 1 >= argc) {
                std::cerr << program << ": --pkg needs the manifest's path\n";
                return false;
            }

            package = argv[++i];
        } else if (argument == "--roots") {
            if (i + 1 >= argc) {
                std::cerr << program << ": --roots needs the table's path\n";
                return false;
            }

            roots = argv[++i];
        } else if (argument == "--runtime") {
            if (i + 1 >= argc) {
                std::cerr << program << ": --runtime needs its directory\n";
                return false;
            }

            runtime = argv[++i];
        } else if (argument.size() > 0 && argument[0] == '-') {
            std::cerr << program << ": unknown option '" << argument << "'\n";
            return false;
        } else if (path.size() > 0) {
            std::cerr << program << ": more than one input file\n";
            return false;
        } else {
            path = argument;
        }
    }

    return true;
}

void Driver::print_usage(std::ostream& out) {
    out << "usage: " << program << " [options] <file.hd>\n"
        << "\n"
        << "options:\n"
        << "  -h, --help          show this message\n"
        << "      --tokens        dump the token stream\n"
        << "      --emit-cpp      write the program as C++, for a C++ compiler\n"
        << "      --emit-ir       write the program's IR, as text to read\n"
        << "      --emit-asm      write the program as x86-64 text, for hasm\n"
        << "      --pretty-print  print the source back from the ast\n"
        << "      --pkg <file>    the manifest ('haard.pkg'), which says what\n"
        << "                      this library is and what it needs. hdc\n"
        << "                      reads it and the manifests it reaches.\n"
        << "                      Without it, the nearest one at or above the\n"
        << "                      input file is used\n"
        << "      --roots <file>  the roots table. Without it the imports of\n"
        << "                      the input file are not followed\n"
        << "      --runtime <dir> the runtime, compiled with the program for\n"
        << "                      --emit-asm; with no input file, it alone\n";
}

// Everything after the command line belongs to the Compilation: it loads the
// entry file, follows its imports and holds every module it reached. What is
// left here is where the output goes and what the exit code is
int Driver::compile() {
    // Neither was written, so the manifest is looked for: beside the entry
    // file first, and then upward, the way git finds '.git' and cargo finds
    // 'Cargo.toml'. A program in three directories is then built by naming
    // one file, which is what a person does all day.
    //
    // It is the Driver that searches and nothing below it. Record 0010's rule
    // is about **imports** -- those never search -- and this is one file
    // found once, before any of that starts. The same discipline that keeps
    // getenv here keeps this here
    if (package.size() == 0 && roots.size() == 0 && path.size() > 0) {
        package = manifest_above(path);
    }

    if (package.size() > 0 && roots.size() > 0) {
        std::cerr << program
                  << ": --pkg and --roots say the same thing two ways; "
                     "write one\n";
        return 2;
    }

    if (package.size() > 0 && !compilation.set_package(package)) {
        std::cerr << program << ": " << compilation.get_error() << '\n';
        return 2;
    }

    if (roots.size() > 0 && !compilation.set_roots(roots)) {
        std::cerr << program << ": " << compilation.get_error() << '\n';
        return 2;
    }

    // the native path's own floor: the C++ path stands on libc, and the
    // runtime's natives would reach nothing there
    if (runtime.size() > 0 && (emit_cpp || emit_ir || !emit_asm)) {
        std::cerr << program << ": --runtime goes with --emit-asm alone\n";
        return 2;
    }

    if (runtime.size() > 0) {
        compilation.set_runtime(runtime);
    }

    // the printer's subject is the file the parser read, so nothing after the
    // parser is asked. Without this a file that prints back perfectly still
    // exits 1, reporting names and types nobody asked about
    if (show_pretty_print) {
        compilation.stop_after_parsing();
    }

    bool ok = compilation.build(path);

    // the tokens are a debugging aid and are printed even when what came
    // after the scanner failed, which is when they are wanted most
    if (show_tokens && compilation.get_module_count() > 0) {
        compilation.get_module(0)->inspect_tokens();
    }

    compilation.print_diagnostics(std::cerr);

    // a failure with no diagnostic behind it is not about the source: a file
    // that is not there, or an entry under no root block
    if (compilation.get_error().size() > 0) {
        std::cerr << program << ": " << compilation.get_error() << '\n';
        return 2;
    }

    if (!ok) {
        return 1;
    }

    if (emit_cpp) {
        emitter.set_compilation(&compilation);

        if (!emitter.emit(std::cout)) {
            std::cerr << program << ": " << emitter.get_error() << '\n';
            return 1;
        }
    }

    // record 0077: the structured form the lowering wrote, for reading. The
    // text is a dump and nothing parses it back
    if (emit_ir) {
        Target target;
        IrProgram ir;
        IrLowerer lowerer;
        IrPrinter printer;

        find_target("x86_64-linux", target);
        lowerer.set_compilation(&compilation);
        lowerer.set_target(&target);
        lowerer.set_program(&ir);

        if (!lowerer.lower()) {
            std::cerr << program << ": " << lowerer.get_error() << '\n';
            return 1;
        }

        printer.set_program(&ir);
        printer.print(std::cout);
    }

    // record 0084: what hasm takes, with the runtime, to make a static ELF
    if (emit_asm) {
        Target target;
        IrProgram ir;
        IrLowerer lowerer;
        X8664Writer writer;

        find_target("x86_64-linux", target);
        lowerer.set_compilation(&compilation);
        lowerer.set_target(&target);
        lowerer.set_program(&ir);

        if (!lowerer.lower() || !lowerer.finish()) {
            std::cerr << program << ": " << lowerer.get_error() << '\n';
            return 1;
        }

        writer.set_program(&ir);
        writer.set_target(&target);
        writer.set_entry_points(path.size() > 0);

        if (!writer.write(std::cout)) {
            std::cerr << program << ": " << writer.get_error() << '\n';
            return 1;
        }
    }

    if (show_pretty_print) {
        pretty_printer.set_module(compilation.get_module(0));

        if (!pretty_printer.print(std::cout)) {
            std::cerr << program << ": nothing to print, the ast is empty\n";
            return 1;
        }
    }

    return 0;
}
