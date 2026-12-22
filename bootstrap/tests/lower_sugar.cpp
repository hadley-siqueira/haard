// One file with its sugar taken apart and no phase after that: what
// tests/sugar cannot show, since it prints once the types have run. The twin
// is ../tools/lower_sugar.hd, and run.sh compares the two on every source of
// the repository.
//
//   lower_sugar <file.hd>...
//
// For each file its diagnostics, the tree written back, and then a node per
// line with where its token points and what the pass marked about it.
#include <haard/module/module.h>
#include <haard/parser/parser.h>
#include <haard/pretty_printer/pretty_printer.h>
#include <haard/scanner/scanner.h>
#include <haard/sugar/sugar_lowerer.h>
#include <iostream>

using namespace haard;

static void dump(Module& module, u32 node, u32 depth) {
    for (; node != 0; node = module.get_ast()->get_node(node)->get_sibling()) {
        AstNode* current = module.get_ast()->get_node(node);
        u32 token = current->get_token();

        std::cout << std::string(depth, ' ') << (int) current->get_kind()
                  << " '" << module.get_token_value(token) << "' "
                  << (int) module.get_tokens()->get_token(token).get_kind()
                  << ' '
                  << module.get_tokens()->get_token(token).get_offset();

        if (module.binds_by_reference(token)) {
            std::cout << " reference";
        }

        if (module.is_pattern_name(token)) {
            std::cout << " flag "
                      << module.get_token_value(
                             module.flag_of_pattern_name(token));
        }

        if (module.get_pattern_length(token) != 0) {
            std::cout << " takes " << module.get_pattern_length(token);
        }

        std::cout << '\n';
        dump(module, current->get_children(), depth + 1);
    }
}

static void lower(const char* path) {
    Module module;
    Scanner scanner;
    Parser parser;
    SugarLowerer sugar;
    PrettyPrinter printer;

    scanner.set_module(&module);
    parser.set_module(&module);
    scanner.get_tokens(path);

    if (!module.get_logger()->has_errors()) {
        parser.parse();
    }

    if (module.get_logger()->has_errors()) {
        module.get_logger()->print(std::cout);
        return;
    }

    sugar.set_module(&module);
    sugar.lower();

    module.get_logger()->print(std::cout);
    printer.set_module(&module);
    printer.print(std::cout);
    dump(module, module.get_ast()->get_root(), 0);
}

int main(int argc, char* argv[]) {
    for (int i = 1; i < argc; i++) {
        std::cout << "=== " << argv[i] << '\n';
        lower(argv[i]);
    }

    return 0;
}
