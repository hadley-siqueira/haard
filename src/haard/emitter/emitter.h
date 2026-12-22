#ifndef HAARD_EMITTER_H
#define HAARD_EMITTER_H

#include <haard/type_table/expression_typer.h>
#include <ostream>
#include <set>
#include <map>
#include <sstream>

namespace haard {
    // Haard as C++, for a C++ compiler to turn into a binary.
    //
    // The point is not readable output. It is that a language with no back end
    // gets one, and that **every architecture with a C++ compiler becomes a
    // target** — haard -> C++ -> cc -> binary. A real back end comes later and
    // will want an intermediate representation; this does not, and the reason
    // it does not is record 0019: the ResolutionTable already holds a type and
    // a declaration for every node, so the tree is annotated and the emitter
    // never has to work anything out. It is the PrettyPrinter's discipline with
    // a table in hand.
    //
    // ## The whole program in one file, in four sections
    //
    // Haard lets a name be used before it is declared and C++ does not, so the
    // output is ordered rather than the input: every type forward declared,
    // then the types, then every function prototyped, then the globals, then
    // the bodies. Inside
    // the second section the order still matters -- a base class and a field
    // held by value have to be complete -- so it is a walk over those two
    // edges, and a cycle in it is reported rather than emitted.
    //
    // ## Every name is mangled, and that is not for tidiness
    //
    // A name becomes 'h<module>_<candidate>_<source name>'. Two reasons, both
    // of them things that go wrong silently otherwise:
    //
    //   Record 0010 puts **two versions of one library in one program**, so
    //   two modules declare 'zip.compress' and they are different code. Source
    //   names collide.
    //
    //   A **method** is named differently, and it has to be: 'm_<name>_<its
    //   parameters>'. Record 0020 says a derived class writing a base's name
    //   and parameters **overrides** it, and in C++ two virtual functions with
    //   different names are two functions -- the derived one would compile,
    //   run, and never be called through a base pointer. Naming a method by
    //   what makes it that method is that rule, written once.
    //
    //   C++ resolves overloads by its own rules, which are not record 0018's:
    //   no numeric conversion here, a ranking by inheritance depth, a literal's
    //   distance from its default type. A call this compiler resolved to one
    //   candidate could resolve to another there. Emitting the candidate's own
    //   name means C++ never chooses anything.
    //
    // A C++ keyword can never be produced either, which is the third thing it
    // buys and the reason locals and parameters are mangled too.
    //
    // ## Sugar
    //
    // What is desugared is desugared **here**, locally, because every piece of
    // it so far is local: 'elif' is 'else if', 'and' and 'not' are '&&' and
    // '!' whichever spelling was written, and a '.' on a pointer is '->'.
    //
    // 'for x in a..b' is **not** here, and the reason is worth writing down:
    // a range has no type (agenda 2.10 leaves it to a decision), so the loop
    // variable has none, so **no program using one gets past the type phase**
    // and no case could reach an emitter for it. Writing one would be code no
    // test could break. It goes in when the range does.
    //
    // When something arrives that needs a name the source never wrote, or a
    // statement where an expression was, it wants a tree-to-tree pass before
    // this one rather than a bigger switch inside it -- the PrettyPrinter is
    // already an oracle for a tree, and an intermediate representation would
    // need a dumper and a suite of its own.
    class Emitter {
        public:
            Emitter();

        public:
            void set_compilation(Compilation* compilation);

            // false when nothing could be emitted, with the reason in
            // get_error. Everything it cannot do says so rather than writing
            // C++ that does something else
            bool emit(std::ostream& out);

            const std::string& get_error();

            // The C++ spelling of a type and of a declaration, once emit has
            // run: what tests/ir_layout needs to ask g++ about the layout of
            // what was emitted, and to compare it with the IR's
            std::string cpp_type(u32 module, u32 type);
            std::string cpp_name(u32 module, u32 candidate);

        private:
            // the sections, in the order they are written
            void emit_forward_declarations();
            void emit_types();
            void emit_prototypes();
            void emit_prototypes_of(u32 module_index);
            void emit_globals();
            void emit_bodies();
            void emit_bodies_of(u32 module_index);

            // a type and everything it needs complete before it: its base and
            // every field it holds by value. The set is what makes it a walk
            // and not a loop that repeats
            void emit_type(u32 module, u32 declaration);

            // Record 0067: a tuple is a struct per shape, named by its
            // mangling so every module spells one shape the same way. It is
            // written in section two, after what it holds by value
            void emit_tuple(u32 module, u32 type);
            void complete(u32 module, u32 type);
            bool is_concrete(u32 module, u32 type);

            // what two tuples' '==' comes to: one comparison per path down
            // to an element that is not a tuple
            // record 0066 through a tuple: whether one is moved by more than
            // its copy, and how one element of '__move' is built
            bool moves(u32 module, u32 type);
            bool tuple_moves(u32 module, u32 type);
            std::string moved_element(u32 module, u32 type,
                                      const std::string& held);

            void equality_of(u32 module, u32 type, const std::string& left,
                             const std::string& right,
                             std::vector<std::string>& paths);
            std::string element_equality(u32 module, u32 type,
                                         const std::string& field,
                                         const std::string& other);
            std::string tuple_type_name(u32 module, u32 type);

            // whether a node's value is a tuple, and the position a tuple's
            // '[n]' wrote
            bool is_a_tuple(u32 module, u32 node);
            u32 position_of(u32 module, u32 node);

            void emit_field(u32 module, u32 node);
            // 'dispatched' is true only in a class: a struct has no vtable
            // (record 0065), and C++ lets a union hold no virtual method
            // (record 0064)
            void emit_method_declaration(u32 module, u32 node,
                                         bool dispatched);
            void emit_function_body(u32 module, u32 node, u32 holder);
            // 'defaults' writes each parameter's default value, which C++
            // takes once and at the declaration. Record 0012 makes arity a
            // range, so leaving them out turns a call the language allows into
            // one C++ has no function for
            void emit_signature(u32 module, u32 node, const std::string& name,
                                bool defaults);
            void emit_parameters(u32 module, u32 node, bool defaults);
            void emit_argument_names(u32 module, u32 node);

            // Hadley, 2026-09-30: a move happens only where '&&x' is written.
            // The move 'init' -- one parameter, a 'T&&' of its own class --
            // is a C++ constructor with a tag first, so g++ never picks it
            // on its own, and 'emit_moved' writes the tag where a class value
            // is built from a 'T&&'
            bool is_move_init(u32 module, u32 declaration, u32 member);
            u32 move_init_of(u32 module, u32 declaration);
            bool emit_moved(u32 module, u32 holder, u32 wanted, u32 node);

            // 'y = &&x': destroy, then the move 'init'
            bool emit_move_assignment(u32 module, u32 node);

            // the C++ constructor and destructor a class's 'init' and
            // 'destroy' become, declared inside the struct and defined outside
            // it like every other method
            void emit_structors(u32 module, u32 declaration,
                                const std::string& holder, bool bodies);
            void emit_main();

            // Record 0051's other two entry points, each answering whether it
            // fits the 'main' it was handed
            bool emit_main_with_argv(u32 candidate);
            bool emit_main_with_a_list(u32 candidate);

            // a method a class declares under this name, its own and not a
            // base's
            u32 method_named(u32 module, u32 declaration,
                             const std::string& wanted);

            // Record 0053: whether a class writes an 'init' taking nothing,
            // which decides whether it needs a do-nothing C++ default
            // constructor for a derived class to bind to
            bool declares_a_nullary_init(u32 module, u32 declaration);

            void emit_statement(u32 module, u32 node);
            void emit_block(u32 module, u32 node);
            void emit_if(u32 module, u32 node);
            void emit_while(u32 module, u32 node);

            // a pattern match: one C++ label per case, a 'break' this emitter
            // writes at the end of every block, and two labels in a row where
            // Haard grouped two patterns under one body
            void emit_switch(u32 module, u32 node);
            std::string label_of(u32 module, u32 subject, u32 pattern);

            // what a group of cases binds at the top of the body it shares,
            // and the pieces that find it
            bool captures_anything(u32 module, u32 node);
            void emit_captures(u32 module, const std::vector<u32>& group,
                               const std::string& held, u32 holder, u32 owner);
            std::string member_of_variant(u32 module, u32 holder, u32 owner,
                                          u32 one_case);
            u32 capture_of(u32 module, u32 scope, u32 name);

            // the name a candidate was declared under, read out of the table
            std::string name_in_table(u32 module, u32 candidate);
            bool is_a_value_switch(u32 module, u32 subject);

            // 'a.__equals(b)' when both sides are a tagged union, which has
            // no C++ '==' of its own
            bool emit_union_comparison(u32 module, u32 node, bool negated);
            void emit_for(u32 module, u32 node);
            void emit_for_part(u32 module, u32 part);
            void emit_binding(u32 module, u32 node);

            // 'a = 1' where nothing declared 'a': a declaration in C++, and
            // its left side is not a use so it is not in the ResolutionTable
            void emit_declaring_assignment(u32 module, u32 node);

            void emit_expression(u32 module, u32 node);

            // The precedence **C++** will read the emitted text with, since
            // C++ is the language the text is written in. Haard's own order is
            // in the parser and the two disagree on five levels -- '**', '|',
            // '^', '&' and the shifts bind tighter than '*' here and looser
            // than '+' there -- so what carries the meaning across is a pair
            // of parentheses this emitter writes. Tighter binds lower
            int precedence_of(u32 module, u32 node);

            // whether this node is emitted as a method call rather than as an
            // operator: an overloaded operator (record 0034), record 0031's
            // assignment, and an enum's comparison. What comes out is a call
            // and a call needs nothing around it
            bool emitted_as_a_call(u32 module, u32 node);

            // a child of an operator, in parentheses when C++ would otherwise
            // read the text the wrong way round. 'limit' is the loosest
            // precedence allowed to stand here unwrapped
            void emit_operand(u32 module, u32 node, int limit);

            void emit_binary(u32 module, u32 node, const std::string& oper);
            void emit_wrapping(u32 module, u32 node, const std::string& oper);
            void emit_wrapping_compound(u32 module, u32 node,
                                        const std::string& oper);
            void emit_step(u32 module, u32 node, const std::string& oper,
                           bool postfix);
            void emit_sign(u32 module, u32 node, const std::string& oper);
            void emit_division(u32 module, u32 node, const std::string& oper);
            void emit_shift(u32 module, u32 node, const std::string& oper);
            bool emit_float_to_whole(u32 module, u32 node, u32 operand);
            std::string arithmetic_helper(u32 which, const std::string& oper);
            std::string emit_checked_helpers();
            bool is_a_fixed_array(u32 module_index, u32 node);
            u32 types_value(u32 module_index, u32 node);
            void emit_unary(u32 module, u32 node, const std::string& oper);
            void emit_postfix(u32 module, u32 node, const std::string& oper);
            void emit_call(u32 module, u32 node);
            // Record 0068: one value given to something of type 'wanted' --
            // converted when it has to be, and held in a temporary when a
            // 'T&' was given what is not a place. Inside an expression C++'s
            // own temporary lives to the end of the statement, which is as
            // long as a call needs; a binding hoists it first, below
            void emit_given(u32 module, u32 holder, u32 wanted, u32 node);

            // a binding's temporaries, written as locals before it so they
            // live as long as the block, and read back by emit_expression
            void hoist_temporaries(u32 module, u32 node);

            void emit_call_arguments(u32 module, u32 arguments, u32 holder,
                                     u32 candidate);
            u32 second_child_of(u32 module, u32 node);
            void emit_member(u32 module, u32 node, bool arrow);
            void emit_identifier(u32 module, u32 node);

            // a declaration's name in the output. The module and the candidate
            // are what make it unique, and the source name is there so that a
            // reader of the C++ can find their way back
            std::string name_of(u32 module, u32 candidate);

            // the same, for the declaration a node names, and the empty string
            // when the node names none
            // the candidate of a method this class declares by this name,
            // 0 when it declares none. Record 0026's family -- 'init',
            // 'destroy' and 'copy' -- is asked for by name and this is the
            // one loop that answers
            // Record 0031, amended 2026-09-06: **everything about
            // construction is 'init'**. The copy constructor is the 'init'
            // whose one parameter is this very class, by value or by
            // reference; there is no method named 'copy', and there will not
            // be one named 'from' or anything else either.
            //
            // 0 when the class declares none, which record 0031 reads as
            // 'this class may not be copied' whenever it also declares
            // 'destroy'
            u32 copy_init_of(u32 module, u32 declaration);

            u32 member_named(u32 module, u32 declaration,
                             const std::string& name);

            // What a binding is given, which is the ONE place a braced
            // literal may be written: '{1, 2, 3}' is a C++ brace initialiser
            // and a brace initialiser initialises a declaration. Anywhere
            // else the sugar pass has already hoisted it into one
            void emit_initialiser(u32 module, u32 expression);

            // A bracket literal bound to a name. Record 0021 makes it a
            // **dynamic** array, so what it becomes is the fixed array it is
            // made of and one call to the constructor that takes a pointer
            // and a count -- not a run of 'add' calls.
            //
            // The fixed array is a file-scope constant when every element is
            // a literal, which is a syntactic test and needs none of agenda
            // 5.3's evaluation. A constant one is then written once for the
            // whole program instead of rebuilt per turn of a loop
            void emit_array_literal(u32 module, u32 node, u32 type,
                                    const std::string& name);

            // Record 0023's conversion, written as the call it is. Haard
            // decides that a 'char*' may become a 'String'; C++ was deciding
            // **how**, which is record 0034's rule surviving in the emission.
            //
            // True when it wrote one. A reference is taken of a temporary, so
            // the const_cast the copy constructor already needs is needed
            // here for the same reason: Haard has no 'const' to write on the
            // parameter (record 0029)
            // Record 0037: whether this node is a literal the typer turned
            // into a construction, and the call that builds it. The choice is
            // read off the literal and never worked out again
            // Record 0041: the entry this symbol has in the table, made
            // the first time the name is seen, and the table itself as C++
            u32 symbol_entry(const std::string& written);
            std::string emit_symbol_table();

            // Record 0057: the three operators C++ has no spelling for. Only
            // the helpers a program actually reached are written, so a
            // program with no '**' and no '//' carries neither
            std::string emit_arithmetic_helpers();

            // Record 0057: 'a in b' is 'b.contains(a)', so the operand on
            // the left of the dot is the one written on the RIGHT of the 'in'
            void emit_membership(u32 module, u32 node, bool negated);

            void emit_power(u32 module, u32 node);
            void emit_floor_division(u32 module, u32 node);

            // '//=' and '>>>=': a helper per type that takes the place by
            // its address, so the place is evaluated once
            void emit_compound(u32 module, u32 node, const std::string& oper);

            // the builtin a node's type is, and BUILTIN_COUNT when its type
            // is not a builtin at all
            u32 builtin_of(u32 module, u32 node);

            // an enum: a C++ 'enum class' over an i32, and whether an
            // expression is the NAME of one, which is what makes 'Colour.red'
            // a '::' and not a '.'
            void emit_enum(u32 module, u32 declaration);

            // the two shapes an enum takes, and what decides between them:
            // a plain 'enum class' when no variant carries anything, and a
            // tag plus a union when one does
            bool carries_a_payload(u32 module, u32 declaration);
            bool holds_a_payload(u32 module, u32 declaration);
            void emit_tagged_union(u32 module, u32 declaration, u32 candidate);
            std::vector<u32> payload_of(u32 module, u32 member);

            // a union whose members are classes has no default constructor,
            // destructor or copy of its own: the tag knows which member is
            // alive, so the struct writes all three
            bool holds_a_class(u32 module, u32 declaration);
            void emit_union_lifetime(u32 module, u32 declaration,
                                     const std::string& name);

            // the comparison a tagged union carries when it can: the same
            // variant, carrying the same things
            void emit_union_equality(u32 module, u32 declaration,
                                     const std::string& name);

            // whether it can -- a class payload with no 'operator==' leaves
            // nothing to compare it with, and says so in words
            bool union_compares(u32 module, u32 declaration, std::string& why);

            // the number a variant's tag holds: the C rule, a counter an
            // explicit value resets, asked by the maker and by the label
            u32 tag_of(u32 module, u32 declaration, u32 wanted);

            // the C++ type a tag is held in: the smallest unsigned width that
            // holds the largest (Hadley, 2026-10-20), which is the IR's
            std::string tag_type(u32 module, u32 declaration);

            // the enum an expression's TYPE names, and the identifier a
            // pattern carries
            u32 enum_of_type(u32 module, u32 node, u32& holder);
            u32 name_of_pattern(u32 module, u32 pattern);
            bool names_an_enum(u32 module, u32 node);

            // the enum an expression names and the member of it a name
            // means, which is how a variant's payload is found
            u32 enum_of(u32 module, u32 node, u32& holder);

            // what a variant is in C++, and the way back from a bare name to
            // the enum that declares it
            void emit_variant(u32 holder, u32 declaration, u32 member,
                              bool as_a_call);

            // the default payload of a variant, one expression per thing it
            // carries
            std::vector<u32> defaults_of(u32 module, u32 member, u32 carries);
            u32 enum_of_variant(u32 holder, u32 candidate);
            u32 variant_of(u32 holder, u32 declaration, u32 module, u32 name);

            // Record 0045: a call whose callee names a type, which is a
            // construction the source wrote rather than one the compiler
            // decided on
            bool is_a_constructing_call(u32 module, u32 node);

            bool is_a_construction(u32 module, u32 node);
            bool emit_construction(u32 module, u32 node);

            bool emit_conversion(u32 module, u32 holder, u32 wanted,
                                 u32 node);

            // the candidate a call names, digging past a '.' or a '->' to the
            // node the typer wrote it on
            bool is_an_rvalue(u32 module, u32 node);

            u32 called_candidate(u32 module, u32 call, u32& holder);

            u32 raw_parameter_of(u32 module, u32 candidate, u32 which);
            u32 parameters_of(u32 module, u32 candidate);
            u32 parameter_of(u32 module, u32 candidate, u32 which);

            bool takes_two(u32 module, u32 candidate,
                           const std::string& name);

            bool is_constant_literal(u32 module, u32 node);

            std::string name_at(u32 module, u32 node);

            // Record 0034, and Hadley's rule for it: the C++ **must not** use
            // C++'s own operator overloading. Haard turned the overload into
            // a method, and this writes the call to that method.
            //
            // True when the node was one, which is what the operator's own
            // emitter case tests before writing the operator itself. So a
            // builtin '+' costs one read of the ResolutionTable and nothing
            // else changed shape
            bool emit_operator(u32 module, u32 node);

            // Record 0031's assignment, which destroys and then copies. It is
            // a method and not a C++ 'operator=' since 2026-09-06 -- record
            // 0034's rule was surviving in the compiler's own emission
            bool emit_copy_assignment(u32 module, u32 node);

            bool declares_copy(u32 module, u32 type);

            // Record 0031 through composition: a class that says nothing
            // about copying but holds, by value, a field or a base that does.
            // It is assigned field by field, each by its own rule, and not by
            // C++'s implicit 'operator=', which would copy an owned pointer
            bool assigns_by_field(u32 module, u32 declaration);
            void emit_assignment_by_field(u32 module, u32 declaration,
                                          const std::string& holder);

            // a method's parameters as a string every module spells the same
            // way, which is what makes an override carry the base's name
            std::string mangle_parameters(u32 module, u32 candidate);
            std::string mangle_type(u32 module, u32 type);

            // 'type name', which is one string and not two because C++ writes
            // an array's length after the name. Every declaration goes through
            // it: a field, a parameter, a local
            std::string declare(u32 module, u32 type, const std::string& name);
            std::string type_name(u32 module, u32 type);

            // the class a candidate is a method of, and 0 when it is not one.
            // A bare name inside a method reaches a field and a method of the
            // class and of its bases (record 0020), and both have to be
            // written 'this->' in C++
            u32 holder_of(u32 module, u32 candidate);

            // the C++ body of one of the standard library's native functions,
            // and "" for every other function in the program. Record 0030
            std::string native_body(u32 module, u32 node);

            std::string name_at_param(u32 module, u32 parameter);


            bool is_pointer(u32 module, u32 node);
            u32 type_at(u32 module, u32 node);

            // the type a declaration was given, which lives on its candidate and
            // not in the ResolutionTable
            u32 declared_type(u32 module, u32 node);

            // whether this declaration is a generic the source wrote, as
            // opposed to a clone record 0002 made of one. The originals are
            // not emitted: they name type parameters nothing bound
            bool is_generic(u32 module, u32 declaration);

            // Record 0058. A value of type 'A -> R' is a pair, written as a
            // struct of its own per distinct function type: the environment
            // and the function taking it. Named by the type's mangling and
            // written the first time it is asked for, into a buffer that goes
            // right after the forward declarations -- a field may hold one --
            // together with a helper that calls one without writing it twice
            std::string function_type_name(u32 module, u32 type);

            // what a closure's body names from outside it, in the order it
            // names them: the locals and the parameters it captures by
            // reference, and whether it reads 'this' -- a field or a method
            // by its bare name counts, since those are written 'this->'
            std::vector<u32> captures_of(u32 module, u32 closure, bool& self);

            // the closure's value where it is written: the environment
            // filled in with the addresses it captures, and the pair
            void emit_closure(u32 module, u32 node);

            // its function and its environment, once per closure: the
            // environment's struct and the function's prototype above the
            // constants, and the function's body below them
            void define_closure(u32 module, u32 node);

            // one environment per closure a body writes, declared at the top
            // of that body. It holds only addresses, and every one of them is
            // in view wherever the closure is, so it is filled in right where
            // the closure is written and never hoisted
            void declare_environments(u32 module, u32 body);
            void closures_inside(u32 module, u32 node, std::vector<u32>& found);

            // a 'def' given where an 'A -> R' is expected: its pair has no
            // environment, and its function is an adapter that drops one
            // record 0071: the adapter a method bound to an object is called
            // through
            std::string bound_adapter_of(u32 module, u32 candidate,
                                         u32 value_module, u32 type);
            std::string adapter_of(u32 module, u32 candidate, u32 value_module,
                                   u32 type);

            // an enum a function type names, declared before the function
            // types are -- they come right after the forward declarations,
            // and an enum is not among those
            void declare_enum_early(u32 module, u32 type);

            std::string closure_name(u32 module, u32 node);

            void fail(const std::string& message);

            AstNodeKind kind_of(u32 module, u32 node);
            u32 child_of(u32 module, u32 node, u32 which);
            std::string text_of(u32 module, u32 node);
            void line(const std::string& text);

        private:
            Compilation* compilation;
            std::ostringstream out;

            // the fixed arrays a bracket literal is made of, when they are
            // constant. Written above the bodies, which is why the bodies are
            // built into a buffer of their own
            // Record 0041. Every distinct symbol of the whole program, by
            // the name it was written with, and the entry it was given in
            // the table below. One map for the compilation, so ':foo' in two
            // modules is one entry and one pointer -- which is the whole of
            // what makes comparing two symbols a pointer comparison
            std::map<std::string, u32> symbols;

            // which of record 0057's helpers this program reached
            bool needs_power_signed;
            bool needs_power_unsigned;
            bool needs_power_floating;
            std::set<std::string> reached_helpers;
            bool needs_index;
            bool needs_float_fit;
            bool needs_floor_division_floating;

            // the helpers '//=' and '>>>=' reached, one per type, by name
            std::map<std::string, std::string> compound_helpers;

            // whether a class wrote a move 'init', so the tag it takes is
            // declared -- and a program without one carries none of it
            bool needs_move_tag;

            // whether the program reached 'std.low_io's '__abort', whose body
            // is C's abort() and so needs <cstdlib> -- included only then, so
            // every other program's head stays the three it always had
            bool needs_abort;

            // whether the support package's intrinsics were written, whose
            // bodies are a memcpy and so need <cstring> (record 0084)
            bool needs_memcpy;

            // a native of the file system was written, so POSIX's headers
            // for stat, a directory and getcwd go in
            bool needs_file_system;

            // the C++ name of one of the support package's free functions
            std::string support_function(const std::string& name);

            std::ostringstream constants;
            u32 constant_count;

            // record 0068: the name each hoisted temporary was written under
            std::map<std::pair<u32, u32>, std::string> hoisted;

            // record 0058's three buffers: the function types, what calls
            // and captures (above the constants), and the closures' bodies
            // (below them), plus what has been written into each
            std::ostringstream functions;
            std::ostringstream callables;
            std::ostringstream closure_bodies;
            std::set<std::string> function_types;
            std::set<std::string> adapters;
            std::set<std::pair<u32, u32>> closures;
            std::set<std::pair<u32, u32>> early_enums;

            // record 0067: one of each tuple shape, as (module, type) for the
            // walk, by name for what has been declared and what written
            std::vector<std::pair<u32, u32>> tuples;
            std::set<std::string> tuple_names;
            std::set<std::string> tuples_written;
            std::set<std::string> tuples_writing;

            // what 'this' is written as: 'this' in a method and the captured
            // pointer inside a closure's function, which is a free function
            std::string self;

            // the class whose method is being written, 0 in a free function
            u32 method_holder;

            // what the function being written gives back, which is where a
            // 'return &&x' is built into -- INVALID_TYPE inside a closure
            u32 returning;
            std::string error;
            u32 indentation;

            // the declarations already written, as (module, declaration), so
            // the walk over what a type needs complete visits each once
            std::set<std::pair<u32, u32>> emitted;
            std::set<std::pair<u32, u32>> emitting;
    };
}

#endif
