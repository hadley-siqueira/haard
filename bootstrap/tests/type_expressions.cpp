// Programs with every expression given a type and every name in it a
// declaration, and no phase after that: what no suite shows node by node. The
// twin is ../tools/type_expressions.hd, and run.sh compares the two on every
// program of the repository's suites.
//
//   type_expressions [<table.tbl, haard.pkg or -> <entry>]...
//
// It opens the classes, for the reason collect_types.cpp gives, and stands in
// for the lowerer of 'for x in' with one that takes no loop apart: that pass
// has no twin in Haard yet.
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
#include <haard/sugar/for_each_lowerer.h>
#include <haard/symbol_table/implicit_collector.h>
#include <haard/type_table/type_collector.h>
#undef private

using namespace haard;

ForEachLowerer::ForEachLowerer() {}
void ForEachLowerer::set_compilation(Compilation*) {}
void ForEachLowerer::set_collector(TypeCollector*) {}
u32 ForEachLowerer::lower(u32, u32, u32, u32&) { return 0; }

static void infer_all(Compilation& program, TypeCollector& types) {
    for (bool grew = true; grew;) {
        grew = false;

        for (u32 i = 0; i < program.modules.size(); i++) {
            if (program.modules[i]->is_parsed()) {
                grew = types.infer(i) || grew;
            }
        }
    }
}

static bool is_an_assignment(AstNodeKind kind) {
    switch (kind) {
    case AST_ASSIGNMENT:
    case AST_PLUS_ASSIGNMENT:
    case AST_MINUS_ASSIGNMENT:
    case AST_TIMES_ASSIGNMENT:
    case AST_DIVISION_ASSIGNMENT:
    case AST_INTEGER_DIVISION_ASSIGNMENT:
    case AST_MODULO_ASSIGNMENT:
    case AST_BITWISE_AND_ASSIGNMENT:
    case AST_BITWISE_OR_ASSIGNMENT:
    case AST_BITWISE_XOR_ASSIGNMENT:
    case AST_BITWISE_LEFT_SHIFT_ASSIGNMENT:
    case AST_BITWISE_RIGHT_SHIFT_ASSIGNMENT:
    case AST_BITWISE_UNSIGNED_RIGHT_SHIFT_ASSIGNMENT:
        return true;

    default:
        return false;
    }
}

static bool is_a_statement(AstNodeKind kind) {
    switch (kind) {
    case AST_LET_DECLARATION:
    case AST_CONST_DECLARATION:
    case AST_BLOCK:
    case AST_PASS:
    case AST_IF:
    case AST_WHILE:
    case AST_SWITCH:
    case AST_FOR:
    case AST_FOR_EACH:
    case AST_RETURN:
    case AST_BREAK:
    case AST_CONTINUE:
    case AST_YIELD:
        return true;

    default:
        return is_an_assignment(kind);
    }
}

// Types what stands in a statement, the way a checker of statements would and
// with nothing checked
struct Walker {
    Compilation* program;
    ExpressionTyper typer;
    Module* module;
    u32 index;
    AstQuery query;
    std::set<std::pair<u32, u32>> done;

    AstNodeKind kind_of(u32 node) {
        return (AstNodeKind) module->get_ast()->get_node(node)->get_kind();
    }

    u32 first_child(u32 node) {
        return module->get_ast()->get_node(node)->get_children();
    }

    u32 sibling_of(u32 node) {
        return module->get_ast()->get_node(node)->get_sibling();
    }

    bool walk_all() {
        bool worked = false;

        for (index = 0; index < program->modules.size(); index++) {
            module = program->get_module(index);
            typer.set_module(index);

            if (!module->is_parsed()) {
                continue;
            }

            query.set_module(module);

            std::vector<u32> declarations;

            for (u32 node = first_child(module->get_ast()->get_root());
                 node != 0; node = sibling_of(node)) {
                if (kind_of(node) != AST_IMPORT) {
                    declarations.push_back(node);
                }
            }

            for (u32 node : declarations) {
                worked = walk_once(node) || worked;

                for (u32 member : query.get_members(node)) {
                    worked = walk_once(member) || worked;
                }
            }
        }

        return worked;
    }

    bool walk_once(u32 node) {
        SymbolTable* table = module->get_symbols();

        if (!done.insert({index, node}).second) {
            return false;
        }

        if (kind_of(node) == AST_FUNCTION) {
            walk(node, table->get_scope(table->scope_owned_by(node))->parent,
                 INVALID_TYPE);
        }

        return true;
    }

    u32 result_of(u32 type) {
        if (module->get_types()->get_type(type)->kind != TYPE_FUNCTION) {
            return INVALID_TYPE;
        }

        return module->get_types()->get_arguments(type).back();
    }

    void walk(u32 node, u32 scope, u32 result) {
        SymbolTable* table = module->get_symbols();
        u32 opened = table->scope_owned_by(node);
        u32 first = first_child(node);

        if (opened != 0) {
            scope = opened;
        }

        switch (kind_of(node)) {
        case AST_FUNCTION:
            result = result_of(
                table->get_candidate(table->candidate_of(node))->type);
            break;

        case AST_CLOSURE:
            result = result_of(module->get_resolutions()->get(node)->type);
            break;

        case AST_RETURN:
            typer.type_of(index, scope, first, result);
            break;

        case AST_IF:
        case AST_ELIF:
        case AST_WHILE:
        case AST_FOR_CONDITION:
            typer.type_of(index, scope, first,
                          module->get_types()->builtin(BUILTIN_BOOL));
            break;

        case AST_SWITCH:
            typer.type_of(index, scope, first, INVALID_TYPE);
            break;

        case AST_FOR_HEAD:
            for (u32 child : query.get_children(node)) {
                if (kind_of(child) == AST_IN) {
                    typer.type_of(index, scope, sibling_of(first_child(child)),
                                  INVALID_TYPE);
                }
            }

            break;

        case AST_BLOCK:
        case AST_FOR_INCREMENT:
            for (u32 child : query.get_children(node)) {
                if (!is_a_statement(kind_of(child))) {
                    typer.type_of(index, scope, child, INVALID_TYPE);
                }
            }

            break;

        default:
            if (is_an_assignment(kind_of(node))) {
                assign(node, scope);
            }

            break;
        }

        for (u32 child : query.get_children(node)) {
            walk(child, scope, result);
        }
    }

    void assign(u32 node, u32 scope) {
        TypeTable* types = module->get_types();
        u32 left = first_child(node);
        u32 right = sibling_of(left);
        u32 to = types->value_of(
            typer.type_of(index, scope, left, INVALID_TYPE));

        typer.type_of(index, scope, right, to);

        if (types->get_type(to)->kind == TYPE_NAMED) {
            typer.overloaded(scope, node, to, right, true);
        } else {
            typer.refuse_a_constant(kind_of(node), right, to);
        }

        typer.given_to(right, to);
    }
};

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

// Every node something was found of: its type, the declaration it means, and
// what the phases after this one ask of it. Numbered as the tree is read, since
// the nodes a pass makes are pushed in an order that means nothing
static void print_node(Module* module, TypeCollector& types, u32 node,
                       u32& count) {
    Resolution* found = module->get_resolutions()->get(node);

    count++;

    if (found->type != 0 || found->candidate != 0) {
        std::pair<u32, u32> variant = module->waiting_variant(node);

        std::cout << "  " << count << ": " << found->type << ' '
                  << found->module << '.' << found->candidate
                  << (module->held_in_temporary(node) ? " held" : "");

        if (variant.second != 0) {
            std::cout << " waited for " << variant.first << '.'
                      << variant.second;
        }

        std::cout << (module->waits_as_function(node) ? " waited" : "")
                  << (types.typer.is_place(node) ? " place" : "")
                  << (types.typer.is_temporary(node) ? " temporary" : "")
                  << '\n';
    }

    for (u32 child = module->get_ast()->get_node(node)->get_children();
         child != 0;
         child = module->get_ast()->get_node(child)->get_sibling()) {
        print_node(module, types, child, count);
    }
}

static void print_nodes(Compilation& program, TypeCollector& types, u32 index) {
    Module* module = program.get_module(index);
    u32 count = 0;

    types.typer.set_module(index);
    print_node(module, types, module->get_ast()->get_root(), count);

    std::cout << "  " << module->get_ast()->nodes.size() << " nodes, "
              << module->get_types()->get_count() << " types\n";
}

static void show(const std::string& table, const std::string& entry) {
    Compilation program;
    TypeCollector types;
    ImplicitCollector implicit;
    Walker walker;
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

    types.set_compilation(&program);
    implicit.set_compilation(&program);

    for (bool grew = true; grew;) {
        grew = false;

        for (u32 i = 0; i < program.modules.size(); i++) {
            if (program.modules[i]->is_parsed()) {
                grew = types.collect(i) || grew;
            }
        }

        for (u32 i = 0; i < program.modules.size(); i++) {
            if (program.modules[i]->is_parsed()) {
                grew = implicit.declare(i) || grew;
            }
        }
    }

    walker.program = &program;
    walker.typer.set_compilation(&program);
    walker.typer.set_collector(&types);

    // the one in Haard starts here, with a collector that typed no closure
    // and built no base
    infer_all(program, types);

    while (walker.walk_all()) {
        infer_all(program, types);
    }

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
