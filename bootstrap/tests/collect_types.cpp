// Programs with every declaration given the type it WROTE, and no phase after
// that: what tests/type_table cannot show, since it prints once the
// expressions have run too. The twin is ../tools/collect_types.hd, and run.sh
// compares the two on every program of the repository's suites.
//
//   collect_types [<table.tbl, haard.pkg or -> <entry>]...
//
// The phases of a Compilation are private, and this stops between two of
// them, so it opens the class instead of the class growing a way to be
// stopped there.
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#define private public
#include <haard/compilation/compilation.h>
#include <haard/type_table/type_collector.h>
#undef private

using namespace haard;

static void print_names(Compilation& program, TypeCollector& types, u32 index) {
    Module* module = program.get_module(index);
    SymbolTable* table = module->get_symbols();

    for (u32 scope = 1; scope < table->get_scope_count(); scope++) {
        for (u32 symbol = table->get_scope(scope)->symbols; symbol != 0;
             symbol = table->get_symbol(symbol)->sibling_or_next) {
            for (u32 one = table->get_symbol(symbol)->candidates; one != 0;
                 one = table->get_candidate(one)->next_candidate) {
                Candidate* found = table->get_candidate(one);

                types.typer.index = index;
                std::cout << "  " << scope << ' '
                          << module->get_strings()->get_text(
                                 table->get_symbol(symbol)->name)
                          << " #" << one << " : " << found->type << ' '
                          << types.typer.name_of(found->type) << " ("
                          << found->super << ' '
                          << types.typer.name_of(found->super) << ")\n";
            }
        }
    }

    for (const Instantiation& made : module->instantiations) {
        std::cout << "  " << made.origin << " made " << made.made << '\n';
    }

    std::cout << "  " << module->get_types()->get_count() << " types\n";
}

static void print_found(const char* how, u32 scope, u32 name,
                        const std::vector<Candidacy>& found) {
    if (found.size() == 0) {
        return;
    }

    std::cout << "  " << how << ' ' << scope << ' ' << name << ':';

    for (const Candidacy& one : found) {
        std::cout << ' ' << one.module << '.' << one.candidate;
    }

    std::cout << '\n';
}

// a few of the module's names from each of its scopes, spread by a stride
static void print_reach(Compilation& program, u32 index) {
    Module* module = program.get_module(index);
    StringTable* strings = module->get_strings();
    NameResolver names;
    u32 count = strings->get_count();

    names.set_compilation(&program);

    for (u32 scope = 1; count > 0 && scope < module->get_symbols()
                                                 ->get_scope_count(); scope++) {
        for (u32 step = 0; step < 6; step++) {
            u32 name = (scope * 7 + step * 13) % count;
            std::string text(strings->get_text(name));

            print_found("bare", scope, name, names.resolve(index, scope, text));
            print_found("here", scope, name,
                        names.resolve_in_module(index, scope, text));
        }
    }

    for (const Dependency& dependency : module->get_dependencies()) {
        for (u32 name = 0; dependency.alias != INVALID_STRING && name < count;
             name++) {
            print_found("alias", dependency.alias, name,
                        names.resolve_qualified(
                            index,
                            std::string(strings->get_text(dependency.alias)),
                            std::string(strings->get_text(name))));
        }
    }
}

// record 0018's list between the module's own types, and to and from a few of
// the builtins
static void print_coercions(Compilation& program, TypeCollector& types,
                            u32 index) {
    u32 count = std::min(
        program.get_module(index)->get_types()->get_count(), 60u);

    for (u32 given = 13; given < count; given++) {
        for (u32 wanted = 13; wanted < count; wanted++) {
            int steps = types.coercion.steps(index, given, wanted);

            if (steps > 0) {
                std::cout << "  " << given << " -> " << wanted << " in "
                          << steps << '\n';
            }

            if (types.coercion.is_moved(index, given, wanted)) {
                std::cout << "  " << given << " moves to " << wanted << '\n';
            }
        }

        if (!types.coercion.may_be_copied(index, given)) {
            std::cout << "  " << given << " is not copied\n";
        }
    }

    std::cout << "  " << program.get_module(index)->get_types()->get_count()
              << " types\n";
}

static void show(const std::string& table, const std::string& entry) {
    Compilation program;
    TypeCollector types;
    bool found = true;

    std::cout << "=== " << entry << '\n';

    if (std::filesystem::path(table).extension() == ".pkg") {
        found = program.set_package(table);
    } else if (table != "-") {
        found = program.set_roots(table);
    }

    // a table with no root for the file has nothing to say here
    if (found && table != "-") {
        found = program.finder.root_of_file(entry) != INVALID_ROOT;
    }

    if (!found) {
        std::cout << "no program\n";
        return;
    }

    program.intern(entry, table == "-" ? INVALID_ROOT
                                       : program.finder.root_of_file(entry));

    for (u32 i = 0; i < program.modules.size(); i++) {
        program.load(i);

        if (program.modules[i]->is_parsed()) {
            program.resolve_imports(i);
            program.lower_sugar(i);
            program.collect_symbols(i);
        }

        // as Compilation::build does, after everything the program reached
        if (i + 1 == program.modules.size()
            && program.support_module == INVALID_MODULE) {
            program.add_support();
        }
    }

    types.set_compilation(&program);

    for (bool grew = true; grew;) {
        grew = false;

        for (u32 i = 0; i < program.modules.size(); i++) {
            if (program.modules[i]->is_parsed()) {
                grew = types.collect(i) || grew;
            }
        }

        for (u32 i = 0; i < program.modules.size(); i++) {
            if (program.modules[i]->is_parsed()) {
                grew = types.declare(i) || grew;
            }
        }
    }

    for (u32 i = 0; i < program.modules.size(); i++) {
        if (!program.modules[i]->is_parsed()) {
            continue;
        }

        std::cout << "module " << i << '\n';
        print_names(program, types, i);
        print_reach(program, i);
        print_coercions(program, types, i);
    }

    program.print_diagnostics(std::cout);
}

int main(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; i += 2) {
        show(argv[i], argv[i + 1]);
    }

    return 0;
}
