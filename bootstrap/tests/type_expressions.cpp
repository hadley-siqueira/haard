// Programs after every phase, the support package's apart: each expression with
// its type, each name in it with its declaration, and what the lowerers and the
// checks wrote. No suite shows that node by node. The twin is
// ../tools/type_expressions.hd, and run.sh compares the two on every program of
// the repository's suites.
//
//   type_expressions [<table.tbl, haard.pkg or -> <entry>]...
//
// It opens the classes, for the reason collect_types.cpp gives.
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

    types.typer.set_module(index);

    for (u32 scope = 1; scope < table->get_scope_count(); scope++) {
        for (u32 symbol = table->get_scope(scope)->symbols; symbol != 0;
             symbol = table->get_symbol(symbol)->sibling_or_next) {
            for (u32 one = table->get_symbol(symbol)->candidates; one != 0;
                 one = table->get_candidate(one)->next_candidate) {
                Candidate* found = table->get_candidate(one);

                std::cout << "  " << scope << ' '
                          << module->get_strings()->get_text(
                                 table->get_symbol(symbol)->name)
                          << " #" << one << " : " << found->type << ' '
                          << types.typer.name_of(found->type) << " ("
                          << found->super << ")\n";
            }
        }
    }

    for (const Instantiation& made : module->instantiations) {
        std::cout << "  " << made.origin << " made " << made.made << '\n';
    }
}

// The tree, and of every node something was found of its type, the declaration
// it means, and what the phases after this one ask of it. With the depth and
// not the index, since the nodes a pass makes are pushed in an order that means
// nothing
static void print_node(Module* module, TypeCollector& types, u32 node,
                       u32 depth) {
    Resolution* found = module->get_resolutions()->get(node);

    std::cout << "  " << depth << ' '
              << (int) module->get_ast()->get_node(node)->get_kind() << ' '
              << module->get_token_value(
                     module->get_ast()->get_node(node)->get_token());

    if (found->type != 0 || found->candidate != 0) {
        std::pair<u32, u32> variant = module->waiting_variant(node);

        std::cout << " : " << found->type << ' '
                  << found->module << '.' << found->candidate
                  << (module->held_in_temporary(node) ? " held" : "");

        if (variant.second != 0) {
            std::cout << " waited for " << variant.first << '.'
                      << variant.second;
        }

        std::cout << (module->waits_as_function(node) ? " waited" : "")
                  << (types.typer.is_place(node) ? " place" : "")
                  << (types.typer.is_temporary(node) ? " temporary" : "");
    }

    std::cout << '\n';

    for (u32 child = module->get_ast()->get_node(node)->get_children();
         child != 0;
         child = module->get_ast()->get_node(child)->get_sibling()) {
        print_node(module, types, child, depth + 1);
    }
}

static void print_nodes(Compilation& program, TypeCollector& types, u32 index) {
    Module* module = program.get_module(index);

    types.typer.set_module(index);
    print_node(module, types, module->get_ast()->get_root(), 0);

    std::cout << "  " << module->get_ast()->nodes.size() << " nodes, "
              << module->get_types()->get_count() << " types\n";
}

static void show(const std::string& table, const std::string& entry) {
    Compilation program;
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
    }

    program.collect_types();
    program.resolve_uses();
    program.check_statements();
    program.check_overrides();

    TypeCollector& types = *program.collector;

    for (u32 i = 0; i < program.modules.size(); i++) {
        if (program.modules[i]->is_parsed()) {
            std::cout << "module " << i << '\n';
            print_names(program, types, i);
            print_nodes(program, types, i);
        }
    }

    program.print_diagnostics(std::cout);
}

int main(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; i += 2) {
        show(argv[i], argv[i + 1]);
    }

    return 0;
}
