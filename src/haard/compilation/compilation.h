#ifndef HAARD_COMPILATION_H
#define HAARD_COMPILATION_H

#include <haard/ast_query/ast_query.h>
#include <haard/module_finder/module_finder.h>
#include <haard/module/module.h>
#include <memory>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace haard {
    // no module: the support package of a compilation that only parsed
    const u32 INVALID_MODULE = 0xffffffff;

    class SwitchLowerer;
    class TypeCollector;
    // Every module of one program, and the loop that finds them.
    //
    // The loop is the whole class: load a file, ask what it imports, resolve
    // each import against the root that file sits in, and put what comes back
    // at the end of the same list being walked. It ends when the walk catches
    // up with the list, which is when nothing new was reached.
    //
    // A module is interned by its resolved path, so a file imported by five
    // others is loaded once. That map is also what lets two modules import
    // each other without the loop spinning: the second time round the file is
    // already there and nothing is appended. Record 0007 allows those cycles,
    // so the loop must not merely survive them, it must not notice them.
    //
    // What it does NOT do yet, and it is deliberate: nothing here decides what
    // happens to an importer whose dependency failed (agenda 4.2), and nothing
    // orders the phases beyond scan-then-parse per file (agenda 4.1). Every
    // module is loaded and every diagnostic is reported; deciding to stop
    // early is a decision that has not been made.
    class Compilation {
        public:
            Compilation();
            ~Compilation();

        public:
            // Without a table the compilation is one file and its imports are
            // not followed, which is what 'hdc file.hd' has always done
            bool set_roots(const std::filesystem::path& table);

            // the same, read from the program's manifest and the manifests it
            // reaches. Nothing below tells the two apart
            bool set_package(const std::filesystem::path& file);
            const std::string& get_error();

            // Record 0084: the runtime the native path stands on, a package
            // of its own in this directory. Every one of its modules is
            // compiled with the program, though nothing imports them, under a
            // root named 'runtime' that sees only itself and gets no prelude:
            // the runtime is below 'std', and cannot stand on it. Called
            // after set_roots or set_package, which start the table over
            void set_runtime(const std::filesystem::path& directory);

            // INVALID_ROOT when there is no runtime
            u32 get_runtime_root();

            // Record 0084: the support package, 'support.math', which is what
            // an operator needs and no instruction gives -- a float's '**' --
            // written in Haard. Its source is inside hdc, and it is compiled
            // with every program on all three paths under a root named
            // 'support' that sees only itself and gets no prelude, as the
            // runtime's. Nothing imports it; what reaches it is the compiler.
            // INVALID_MODULE once stop_after_parsing was asked for
            u32 get_support_root();
            u32 get_support_module();

            // whether a free function of this module is one of the support
            // package's intrinsics, 'bits_of' and 'f64_of_bits': declared
            // there with a 'pass' body, which the compiler writes -- a
            // 'bitcast' in the IR, a memcpy on the C++ path
            bool is_intrinsic(Module* module, const std::string& name);

            // Stop once the entry file has been scanned and parsed, running
            // nothing after it. What '--pretty-print' asks for: the printer
            // writes back the tree the parser built, so an import that
            // resolves to nothing, a name nothing declares and a type that
            // does not check are all questions about a **program** while the
            // printer's subject is a **file**. None of them says anything
            // about whether the file was printed back correctly, and
            // reporting one is noise about work that is not being done.
            //
            // It also means the imports are not followed, so this is the
            // entry file alone -- which is what the printer prints anyway
            void stop_after_parsing();

            // loads the entry file and everything its imports reach, and the
            // runtime's modules after it. False when any module logged an
            // error, or when the entry file is under no root of the table. An
            // empty entry is the runtime alone, which its own tests ask for
            bool build(const std::filesystem::path& entry);

        public:
            u32 get_module_count();
            Module* get_module(u32 index);

            bool has_errors();

            // in module order, which is load order: the entry file first and
            // then whatever it reached, so the same program prints the same
            // diagnostics in the same sequence every time
            void print_diagnostics(std::ostream& out);

        private:
            // the index of the module for this path, loading nothing. New
            // paths are appended to the list the loop is walking
            u32 intern(const std::filesystem::path& path, u32 root);

            void load(u32 index);

            // resolves every import of this module and records what each one
            // reached on the module itself, in source order. Record 0013 made
            // that order load-bearing: an import binds nothing into the
            // importer's own tables, so a lookup walks this list and the
            // first module that answers is the one record 0009 means
            void resolve_imports(u32 index);

            // and what the table gives every module without its having
            // written it, appended AFTER the imports the source wrote --
            // which is record 0009's 'the prelude after the imports' with no
            // step added to the lookup, since the flat walk already reads
            // this list in order. Record 0033
            void add_prelude(u32 index);

            // whether this module already depends on that one. Record 0033's
            // second guard, and it is not cosmetic: NameResolver::gather
            // appends without de-duplicating, so a module that also **wrote**
            // a prelude import would offer every candidate twice and turn a
            // good call into an ambiguous one
            bool has_dependency(u32 index, u32 target);

            // record 0025's Ast -> Ast pass, and record 0032's use of it.
            // It runs BEFORE the symbols are collected because it writes a
            // declaration -- a template string becomes a local String and a
            // run of 'append' calls -- and everything after it reads an
            // ordinary tree
            void lower_sugar(u32 index);

            void collect_symbols(u32 index);

            // a second walk, after the first has finished, because a type
            // written in the entry file may name a declaration of a module the
            // loop had not reached yet when it passed over it
            void collect_types();

            // the second half of it: what each binding was given, and every
            // 'for x in' and 'switch' that has to be taken apart. Asked again
            // for the clones the checks make (record 0054)
            void infer_types();

            // a third walk, after the first has finished, because a use in
            // the entry file may name a symbol of a module the loop had not
            // reached yet when it passed over it
            void resolve_uses();

            // the last walk, and it needs every declaration typed: a 'return'
            // is checked against the signature its function got in
            // collect_types, and that signature may name a module this one
            // reached later. Where it sits among the others does not change
            // what is printed -- the Logger sorts a module's diagnostics by
            // offset before printing them
            void check_statements();

            // and what every method overrides, which needs every module's
            // declarations typed: a base may live in a module this walk
            // reached later. Record 0020
            void check_overrides();

            void report(Module* module, u32 import, const std::string& message);

        private:
            // Record 0054. The one TypeCollector of the whole compilation,
            // and it has to be one: 'catch_up' re-walks a module that grew,
            // and it decides what is new by a mark it keeps. A second
            // collector starts with that mark at zero, so its first catch_up
            // re-walks the module in the **written** pass and overwrites
            // every inferred binding with nothing. The statement checker
            // instantiates now (a call may carry type arguments), so it needs
            // this one and not one of its own
            std::unique_ptr<TypeCollector> collector;

            // and the one SwitchLowerer, which keeps what it looked at
            std::unique_ptr<SwitchLowerer> switches;

            ModuleFinder finder;
            AstQuery query;

            std::vector<Module*> modules;
            std::vector<std::filesystem::path> paths;

            // resolved path -> module index. Record 0010's cost 4 rests on
            // this being the key: two roots that the generator wrote as the
            // same directory are one module, for free
            std::map<std::string, u32> by_path;

            bool has_table;

            u32 runtime_root;

            u32 support_root;
            u32 support_module;

            void add_support();

            // as it was given, for a message
            std::filesystem::path runtime_directory;

            // whether to stop once every module has parsed. Set by
            // stop_after_parsing and read once, in build
            bool parsing_only;
            std::string error;
    };
}

#endif
