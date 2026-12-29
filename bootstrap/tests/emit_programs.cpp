// Each program given, as the C++ the emitter writes for it. The twin is
// ../tools/emit_programs.hd, and run.sh compares the two on every program of
// the repository's suites and on the bootstrap itself.
//
//   emit_programs [<table.tbl, haard.pkg or -> <entry>]...
#include <haard/compilation/compilation.h>
#include <haard/emitter/emitter.h>
#include <filesystem>
#include <iostream>
#include <string>

using namespace haard;

static void show(const std::string& table, const std::string& entry) {
    Compilation program;
    Emitter emitter;
    bool found = true;

    std::cout << "=== " << entry << '\n';

    if (std::filesystem::path(table).extension() == ".pkg") {
        found = program.set_package(table);
    } else if (table != "-") {
        found = program.set_roots(table);
    }

    if (!found || !program.build(entry)) {
        program.print_diagnostics(std::cout);
        std::cout << "did not check\n";
        return;
    }

    emitter.set_compilation(&program);

    if (!emitter.emit(std::cout)) {
        std::cout << "cannot emit: " << emitter.get_error() << '\n';
    }
}

int main(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; i += 2) {
        show(argv[i], argv[i + 1]);
    }

    return 0;
}
