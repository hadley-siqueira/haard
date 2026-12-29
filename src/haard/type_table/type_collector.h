#ifndef HAARD_TYPE_COLLECTOR_H
#define HAARD_TYPE_COLLECTOR_H

#include <haard/sugar/for_each_lowerer.h>
#include <haard/ast/ast_builder.h>
#include <haard/symbol_table/implicit_collector.h>
#include <haard/type_table/expression_typer.h>
#include <map>
#include <set>

namespace haard {
    // Gives every declaration of a module its type. The symbol side of the
    // family says what names exist; this says what each of them is.
    //
    // It runs over the symbol table and not over the tree, because that is
    // where the declarations already are: every scope, every name, every
    // candidate. What a candidate is comes from its kind, and where its type
    // names resolve comes from the scope it sits in -- a field's type is
    // written inside the class, so a generic parameter of that class is in
    // view exactly where the field's candidate lives.
    //
    // The one that is not in the scope it needs is a function: its candidate
    // sits in the module or the class, while its parameters and its own
    // generic parameters live in the scope it opened. So this reads
    // Scope::owner backwards for the same reason the UseResolver does.
    //
    // A 'let' with no written type gets the type of what it was given, which
    // is record 0018's inference: 'let a = 1' is an i32 because an integer
    // literal with nothing expected is one. A 'let' that writes a type instead
    // hands it down, so the literal in 'let n: i64 = 1' is an i64 and never
    // converted.
    class TypeCollector {
        public:
            // The names this module declares by assigning to them, in what
            // nobody has asked about yet (record 0027). It is asked between
            // the rounds of 'collect', once every base is there; 'infer' asks
            // it itself, for the clones inferring makes
            bool declare(u32 module);

            // Type whatever this module has grown that nobody has typed yet,
            // now rather than on the next sweep.
            //
            // Record 0002 clones a generic into the module that DECLARED it,
            // and inferring is one of the passes that does so -- 'let xs =
            // [1, 2, 3]' makes 'Array<i32>' while module 0 is being walked,
            // and the clone lives in module 1. Module 1's own walk comes
            // later in the sweep, so until then the clone's methods have no
            // signature and 'let n = xs.length()' three lines down was 'no
            // length takes these arguments'.
            //
            // Repeating the sweep does not help: the complaint was already
            // reported. The clone has to be typed the moment it is made
            void catch_up(u32 module);

            // Records 0045 and 0052, and it is the half of catch_up that a
            // clone made in the module being walked needs. 'Box<i32>(7)'
            // instantiates while module 0 is mid-walk, so catch_up returns at
            // once -- the walk will reach the clone, but on a later round,
            // and the construction is asking for its 'init' NOW. So this one
            // candidate is typed here: a function's signature, or a class's
            // own type, which is what 'this' inside its methods reads.
            //
            // Safe to repeat, which is what makes it a request and not a
            // pass: signature_of reads the tree and interns, so the walk
            // builds the same answer again when its turn comes. What must not
            // repeat -- require_default_construction, which reports -- stays
            // with the walk
            void type_signature_now(u32 module, u32 candidate);

            // Record 0058. What is declared inside a closure is typed when the
            // closure is, and never by the sweep: a parameter with no type
            // written takes one from where the closure goes, and that is only
            // known once the expression holding the closure is typed -- which
            // for a closure given to a call on a line of its own is the
            // statement checker, a phase after this one. Typed by the sweep,
            // 'let y = x * 2' inside it would read an x that is nothing yet.
            //
            // So the ExpressionTyper types the parameters and then asks for
            // the rest here, once per closure -- which is
            // what the typer asks first, because both of the typers that may
            // reach a closure share this collector
            void type_locals_of_closure(u32 module, u32 closure);

            // true the first time a closure is asked about and false after,
            // so the one typer that gets there first types it and the other
            // reads what it recorded
            bool claim_closure(u32 module, u32 closure);

            // the closure, or 0, whose body this scope is inside -- the
            // nearest one, since a closure written inside another is typed on
            // its own when the outer body reaches it
            u32 closure_around(u32 module, u32 scope);

            TypeCollector();

        public:
            void set_compilation(Compilation* compilation);

            // Two passes, and they cannot be one. The first gives every
            // declaration the type it **wrote** -- signatures, fields,
            // parameters, bases. The second infers what a binding was
            // **given**, and that needs every module's declarations already
            // typed, because 'let p = make(1)' resolves a call whose candidate
            // may live in a module the first pass had not reached.
            //
            // It is the same reason the use pass is a walk of its own: a phase
            // that reads across modules cannot run inside the walk that fills
            // them.
            //
            // Each gives back whether it typed anything, because record
            // 0002's instantiation clones a declaration into the module that
            // **declared** the generic -- which may be a module this walk has
            // already passed. So the caller goes round again until a round
            // types nothing
            bool collect(u32 module);
            bool infer(u32 module);

        private:
            // 'given' is false in the first pass, where a binding keeps only
            // the type it wrote, and true in the second
            u32 type_of(u32 candidate, u32 scope, bool given);

            bool walk(u32 index, bool given);
            void enter(u32 index, Module* module);
            void written_pass(u32 candidate, u32 scope);

            // a 'def': the parameter types in source order and the return type
            // last, per record 0016. A missing return type is void, which is
            // what a function that states none returns
            u32 signature_of(u32 node, u32 scope);

            // a field, a parameter, a binding: what it wrote, or what it was
            // given when it wrote nothing. 'written' is what the first pass
            // built and is handed in rather than built again -- rebuilding it
            // would ask the same questions of the same tree and report every
            // answer twice
            // 'keeps_reference' is record 0040's loop variable, the one
            // binding with no type written that is a reference to what it was
            // given. Every other one is a copy of it (record 0062)
            u32 written_or_inferred(u32 node, u32 scope, u32 written,
                                    bool keeps_reference = false);

            // the type a class, a struct or a union derives from, and
            // INVALID_TYPE for everything else
            // what a variant of an enum carries, flattened: a tuple
            // payload is its elements, anything else is itself
            std::vector<u32> payload_of(u32 written, u32 scope);

            // whether a type is a class that owns something, which a union
            // cannot hold until its lifetime is managed
            bool owns_something(u32 type);

            // what a 'case' capture is: the thing its variant carries at the
            // position the name was written in
            u32 capture_of(u32 switch_node, u32 one_case, u32 candidate,
                           u32 scope);

            // the name a candidate was declared under, which is the symbol's
            // and not the candidate's
            std::string name_of_candidate(u32 scope, u32 candidate);

            u32 super_of(u32 candidate, u32 scope);

            // Record 0026 runs a class's own 'init' with no arguments wherever
            // a value of it comes into being with none written: a local, a
            // global, a field held by value, and the base of a class being
            // built. A class whose every 'init' needs an argument cannot do
            // that, and there is no syntax yet for writing a base's arguments.
            //
            // A class that wrote **no** 'init' is not that case and never was:
            // C++ builds it for nothing, and its implicit constructor runs the
            // constructors of its class-typed fields down the whole chain --
            // checked by running one, 2026-09-05. So there is nothing to
            // generate, and the only thing 5.5 was ever about is **where the
            // question is asked**.
            //
            // It was asked in the emitter, which meant 'hdc file.hd' said the
            // program was fine and 'hdc --emit-cpp file.hd' said it was not,
            // and the message it gave had no file, no line and no caret --
            // alone among this compiler's diagnostics. It belongs here, where
            // a declaration gets its type, which is also the one place that
            // holds the node to point at
            void require_default_construction(u32 candidate);

            // whether a value of this type can come into being with no
            // arguments written. True for everything that is not a class
            bool builds_with_nothing(u32 type);

            // Record 0053. Whether this class writes 'super(...)' in every
            // 'init' it declares, which is what lets it derive from a base
            // that can only be built with arguments. A class that declares no
            // 'init' at all answers false: there is nowhere to write one
            bool every_init_calls_super(u32 declaration);

            // whether this subtree holds a call whose callee is 'super'
            bool holds_a_super_call(u32 node);

            // the identifier a declaration was named with, which is where a
            // diagnostic about the declaration points. NOT the written type:
            // a composite type node carries no token of its own and reporting
            // at one lands on the first token of the file
            u32 name_node_of(u32 declaration);

            void report(u32 node, const std::string& message);

            // Record 0072: a capture the sugar pass wrote for a bare name in
            // a tuple pattern, which is a VARIANT when the enum of its element
            // has one by that name. Then its 'let' is rewritten in place as a
            // switch over the element whose one case is that variant and
            // holds the rest of the case, and whose 'default' puts the flag
            // the chain is asked by back down -- so the next case is tried.
            // Asked when the capture is typed: after its element, before the
            // body that might read the name
            bool names_a_variant(u32 binding, u32 scope);
            void match_the_variant(u32 binding, u32 scope);
            u32 parent_of(u32 root, u32 node);

        private:
            Compilation* compilation;
            TypeBuilder builder;
            ExpressionTyper typer;
            Coercion coercion;
            ImplicitCollector implicit;

            // Record 0040, and it runs from here rather than from a phase of
            // its own in Compilation::build for one reason: the ORDER. A
            // foreach is taken apart when the loop variable's candidate is
            // typed, which is where the source wrote it -- after the sequence
            // it walks and before whatever the body says about the element.
            // A pass after this one would reach 'let y = x' too late, with x
            // already typed by nothing and the mark past it
            ForEachLowerer lowerer;

            Module* module;
            u32 index;

            // the modules a walk is inside, so that catching one up while
            // it is being walked does not start a second walk over the
            // candidates the first is in the middle of
            std::set<u32> walking;

            std::map<u32, u32> scope_of;

            // per module, the last candidate each pass has typed. A round
            // takes only what is past the mark, so re-entering a module that
            // grew costs the new declarations and reports nothing twice
            std::map<u32, u32> collected;
            std::map<u32, u32> inferred;

            // record 0058's closures already typed, by module and node
            std::set<std::pair<u32, u32>> closures;

            // the clones whose base 'type_signature_now' already built, and
            // reported about
            std::set<std::pair<u32, u32>> based;
    };
}

#endif
