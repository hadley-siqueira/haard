#include <haard/ast_query/ast_query.h>
#include <haard/emitter/emitter.h>
#include <cmath>
#include <cstdio>

using namespace haard;

// the builtins as C++ writes them. 'char' is the language's own and not a
// stand-in for u8, so it stays 'char': 'unsigned char' is what uint8_t is, and
// 'init(c : char)' beside 'init(b : u8)' would be one constructor. Record 0081
// has it unsigned by the compiler's flag, which the emitted file checks
static const char* BUILTIN_CPP[] = {
    "uint8_t", "uint16_t", "uint32_t", "uint64_t",
    "int8_t", "int16_t", "int32_t", "int64_t",

    // Record 0050. The pair from <cstdint> that is defined as wide as a
    // pointer, and not <cstddef>'s size_t and ptrdiff_t: what makes these two
    // worth having is that a pointer fits in them, and intptr_t says exactly
    // that where size_t says 'as big as the biggest object'. They are the
    // same width everywhere that matters and this one is the promise Haard
    // is making
    "intptr_t", "uintptr_t",

    "float", "double", "bool", "void", "char",

    // Record 0041. A symbol is a pointer into a table this emitter builds,
    // and both halves of it are const: the table cannot be written through
    // and neither can what it points at
    "const char*"
};

// the unsigned builtin of the same width, which is what record 0057's '>>>'
// shifts through
static const char* unsigned_twin(u32 which) {
    switch (which) {
    case BUILTIN_I8: return "uint8_t";
    case BUILTIN_I16: return "uint16_t";
    case BUILTIN_I32: return "uint32_t";
    case BUILTIN_I64: return "uint64_t";
    case BUILTIN_ISIZE: return "uintptr_t";
    default: break;
    }

    return nullptr;
}

// Record 0083. What 'a + b' is computed in so that it wraps: C++ leaves a signed
// overflow undefined and an unsigned one defined. Anything narrower than an int
// is promoted to a signed int first, where two u16 can overflow, so those go
// through uint32_t too. None for the three already computed in a type that wraps
static const char* wrapping_type(u32 which) {
    switch (which) {
    case BUILTIN_U8: case BUILTIN_U16: case BUILTIN_I8: case BUILTIN_I16:
    case BUILTIN_I32: case BUILTIN_CHAR:
        return "uint32_t";
    case BUILTIN_I64: return "uint64_t";
    case BUILTIN_ISIZE: return "uintptr_t";
    default: break;
    }

    return nullptr;
}

// the three whose own storage has to be written as unsigned: a narrower one is
// computed in an int and converted back on the way in, which is already defined
static bool is_written_through_its_twin(u32 which) {
    return which == BUILTIN_I32 || which == BUILTIN_I64 || which == BUILTIN_ISIZE;
}

static bool is_an_unsigned_whole_number(u32 which) {
    return which != BUILTIN_COUNT && is_a_whole_number((BuiltinType) which)
           && !is_signed((BuiltinType) which);
}

Emitter::Emitter() {
    compilation = nullptr;
    indentation = 0;
    needs_power_signed = false;
    needs_power_unsigned = false;
    needs_power_floating = false;
    needs_floor_division_floating = false;
    needs_move_tag = false;
    needs_abort = false;
    needs_memcpy = false;
    needs_file_system = false;
    needs_index = false;
    needs_float_fit = false;
    self = "this";
    method_holder = 0;
    returning = INVALID_TYPE;
}

void Emitter::set_compilation(Compilation* compilation) {
    this->compilation = compilation;
}

const std::string& Emitter::get_error() {
    return error;
}

void Emitter::fail(const std::string& message) {
    // the first reason is the one that is true; everything after it is a
    // consequence of having stopped
    if (error.size() == 0) {
        error = message;
    }
}

// A generic declaration is not a class, it is what one is made from: record
// 0002 turns every use of it into a clone, and the clones are what the program
// is written in terms of. Emitting the original too would write C++ naming
// type parameters nothing bound.
//
// A clone has the parameters in its tree as well -- it is a copy -- so the
// question is not whether they are there but whether this declaration is one
// the source wrote
bool Emitter::is_generic(u32 module_index, u32 declaration) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    if (query.get_generic_parameters(declaration).size() == 0) {
        return false;
    }

    u32 candidate = module->get_symbols()->candidate_of(declaration);

    return candidate == 0 || module->get_instantiation(candidate) == nullptr;
}

bool Emitter::emit(std::ostream& stream) {
    out.str("");
    constants.str("");
    constant_count = 0;
    symbols.clear();
    error.clear();
    indentation = 0;
    emitted.clear();
    emitting.clear();
    functions.str("");
    callables.str("");
    closure_bodies.str("");
    function_types.clear();
    adapters.clear();
    closures.clear();
    early_enums.clear();
    tuples.clear();
    tuple_names.clear();
    tuples_written.clear();
    tuples_writing.clear();
    compound_helpers.clear();
    reached_helpers.clear();
    needs_move_tag = false;
    needs_abort = false;
    needs_memcpy = false;
    needs_file_system = false;
    needs_index = false;
    needs_float_fit = false;
    self = "this";
    method_holder = 0;
    returning = INVALID_TYPE;

    if (compilation->get_module_count() == 0) {
        fail("nothing to emit");
        return false;
    }

    out << "// generated by hdc -- do not edit\n";
    out << "#include <cstdint>\n";

    // record 0030: the native functions of 'std.low_io' are written in terms
    // of C's stdio. Always included rather than only when one of them is
    // reached -- an unused include costs a program nothing, and asking would
    // mean walking the whole call graph before the first line is written
    out << "#include <cstdio>\n";

    // record 00XX: a tagged union whose payload is a class constructs and
    // destroys the member the tag says is alive, by hand
    out << "#include <new>\n\n";

    // record 0081: a char has no sign, and only the C++ compiler's flag can
    // say so. A build without it stops here rather than running a program
    // that reads every byte past 127 wrong
    out << "static_assert((char) -1 > 0, \"a Haard char has no sign: compile "
           "with -funsigned-char\");\n\n";

    emit_forward_declarations();

    // record 0058: the function types go between the forward declarations
    // and the types, and they are only known once everything has been
    // written -- so what is above them is set aside and spliced back
    std::string forward = out.str();

    out.str("");
    emit_types();

    // what holds itself, or derives from itself, is refused in there, and every
    // walk below over what a type is made of would follow it round for ever
    if (error.size() > 0) {
        return false;
    }

    emit_prototypes();
    // Everything that can hold a bracket literal is built into a buffer of
    // its own, so that the constant arrays those literals need can be written
    // **above** it: a literal becomes a file-scope array plus a constructor
    // call, and the array has to be declared before whatever names it.
    //
    // The globals are inside that buffer and not above it, which is not a
    // detail: 'let shared = [1, 2, 3]' at module level is a global, and with
    // the splice one line higher its array came out after the line that used
    // it and only a C++ compiler said so
    std::string head = out.str();

    out.str("");
    emit_globals();
    emit_bodies();
    emit_main();

    std::string body = out.str();

    out.str("");

    // Record 0084: the support package, when the program reached it, which
    // is only through a float's '**' today. Its prototypes go above the
    // helpers, which call '__pow', and its bodies below them, since they may
    // reach a helper of their own: so they are written before the helpers are
    std::string support_prototypes;

    if (needs_power_floating) {
        emit_prototypes_of(compilation->get_support_module());
        support_prototypes = out.str() + "\n";
        out.str("");
        emit_bodies_of(compilation->get_support_module());
        body += out.str();
        out.str("");
    }

    // Record 0041's table first of the three: a fixed array literal in the
    // constants below may hold nothing that names a symbol today, and a
    // global may -- so the one thing everything else can point into is
    // written before either
    // the helpers after the bodies were written, because writing them is what
    // says which ones this program reached -- and above the bodies in the
    // file, because that is where a C++ function has to be declared
    //
    // Record 0058's closures and adapters sit on either side of the
    // constants: what calls a function value and what a closure captures
    // needs only the types, and a closure's body may name a constant
    // the tag a move 'init' is told apart by, when the program wrote one
    // first, since it decides whether <cstdlib> is needed
    std::string arithmetic = emit_arithmetic_helpers();

    out << forward << (needs_abort ? "#include <cstdlib>\n\n" : "")
        << (needs_memcpy ? "#include <cstring>\n\n" : "")
        << (needs_file_system ? "#include <sys/stat.h>\n#include <dirent.h>\n"
                                "#include <unistd.h>\n\n"
                              : "")
        << (needs_move_tag ? "struct __haard_move {};\n\n" : "")
        << functions.str() << head << support_prototypes << callables.str()
        << emit_symbol_table() << arithmetic << constants.str()
        << closure_bodies.str() << body;

    if (error.size() > 0) {
        return false;
    }

    stream << out.str();

    return true;
}

// Section one. Every type in the program, named and nothing else, so that a
// pointer to one may appear anywhere below without the definition being in
// front of it -- which is most of what Haard allows and C++ does not
void Emitter::emit_forward_declarations() {
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        Module* module = compilation->get_module(i);
        AstQuery query;

        query.set_module(module);

        for (u32 declaration : query.get_declarations()) {
            AstNodeKind kind = kind_of(i, declaration);

            if (kind != AST_CLASS && kind != AST_STRUCT && kind != AST_ENUM
                && kind != AST_UNION) {
                continue;
            }

            if (is_generic(i, declaration)) {
                continue;
            }

            u32 candidate = module->get_symbols()->candidate_of(declaration);

            if (candidate == 0) {
                continue;
            }

            // An enum too, declared the way it is defined: a scoped enum
            // over its tag type, or the struct a tagged union is. A method
            // taking one by value only needs it declared, and the order
            // section two writes the types in follows fields and bases --
            // not parameters. So 'def make : i32 @kind : AstNodeKind' in a
            // class emitted before the enum was a C++ error: found by the
            // bootstrap's AstBuilder, whose makers all take a kind
            if (kind == AST_ENUM && !carries_a_payload(i, declaration)) {
                out << "enum class " << name_of(i, candidate) << " : "
                    << tag_type(i, declaration) << ";\n";
                continue;
            }

            out << (kind == AST_UNION ? "union " : "struct ")
                << name_of(i, candidate) << ";\n";
        }
    }

    // Record 0067: every tuple any module's table holds, one struct per
    // shape. Its name is its mangling, which spells a shape the same way in
    // every module, so a shape two modules both use is declared once
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        TypeTable* types = compilation->get_module(i)->get_types();

        for (u32 type = 1; type < types->get_count(); type++) {
            if (types->get_type(type)->kind != TYPE_TUPLE
                || !is_concrete(i, type)) {
                continue;
            }

            std::string name = tuple_type_name(i, type);

            if (tuple_names.insert(name).second) {
                tuples.push_back(std::make_pair(i, type));
                out << "struct " << name << ";\n";
            }
        }
    }

    out << "\n";
}

// Section two. A base class and a field held by value have to be complete, so
// the order is a walk over those two edges and not the order the source wrote
void Emitter::emit_types() {
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        Module* module = compilation->get_module(i);
        AstQuery query;

        query.set_module(module);

        for (u32 declaration : query.get_declarations()) {
            AstNodeKind kind = kind_of(i, declaration);

            if ((kind == AST_CLASS || kind == AST_STRUCT || kind == AST_ENUM
                 || kind == AST_UNION)
                && !is_generic(i, declaration)) {
                emit_type(i, declaration);
            }
        }
    }

    // the tuples no type holds, which are most of them: a field holding one
    // has already written it, through the same walk
    for (const std::pair<u32, u32>& one : tuples) {
        emit_tuple(one.first, one.second);
    }
}

// Record 0067. A tuple is a struct with one field per element, 'e0', 'e1',
// and nothing else: C++ copies, destroys and builds it from a braced list
// member by member, by each member's own constructor. What it holds by value
// has to be complete first, which is emit_type's walk
void Emitter::emit_tuple(u32 module_index, u32 type) {
    std::string name = tuple_type_name(module_index, type);

    if (tuples_written.count(name) > 0) {
        return;
    }

    if (tuples_writing.count(name) > 0) {
        fail("a tuple that holds itself has no size");
        return;
    }

    tuples_writing.insert(name);

    std::vector<u32> elements =
        compilation->get_module(module_index)->get_types()->get_arguments(type);

    for (u32 element : elements) {
        complete(module_index, element);
    }

    tuples_writing.erase(name);

    if (error.size() > 0) {
        return;
    }

    tuples_written.insert(name);

    out << "struct " << name << " {\n";

    for (u32 i = 0; i < elements.size(); i++) {
        out << "    "
            << declare(module_index, elements[i], "e" + std::to_string(i))
            << ";\n";
    }

    // record 0031's assignment, written the way a class holding such a field
    // gets it: each element by its own rule. The second one takes what has
    // no name, '(a, b)' on the right of an '=', and reads it as a place
    if (declares_copy(module_index, type)) {
        out << "\n    void m_assign(" << name << "& other) {\n"
            << "        if (this == &other) {\n            return;\n"
            << "        }\n\n";

        for (u32 i = 0; i < elements.size(); i++) {
            std::string field = "e" + std::to_string(i);

            if (declares_copy(module_index, elements[i])) {
                out << "        " << field << ".m_assign(other." << field
                    << ");\n";
            } else {
                out << "        " << field << " = other." << field << ";\n";
            }
        }

        out << "    }\n\n"
            << "    void m_assign(" << name << "&& other) {\n"
            << "        m_assign(other);\n    }\n";
    }

    // Record 0066 element by element: a tuple holding something that has a
    // move 'init' is moved by moving that, and copying the rest. A function
    // and not a constructor, because a constructor would make the struct no
    // longer an aggregate and every '{a, b}' above would stop building one
    if (tuple_moves(module_index, type)) {
        out << "\n    static " << name << " __move(" << name << "& o) {\n"
            << "        return " << name << "{";

        for (u32 i = 0; i < elements.size(); i++) {
            out << (i > 0 ? ", " : "")
                << moved_element(module_index, elements[i],
                                 "o.e" + std::to_string(i));
        }

        out << "};\n    }\n\n"
            << "    void m_move_assign(" << name << "& o) {\n";

        for (u32 i = 0; i < elements.size(); i++) {
            std::string field = "e" + std::to_string(i);

            // a class's takes the 'T&&' its move 'init' does, and a tuple's
            // takes the place
            if (moves(module_index, elements[i])
                && compilation->get_module(module_index)->get_types()
                           ->get_type(elements[i])->kind == TYPE_TUPLE) {
                out << "        " << field << ".m_move_assign(o." << field
                    << ");\n";
            } else if (moves(module_index, elements[i])) {
                std::string kind = declare(module_index, elements[i], "");

                out << "        " << field << ".m_move_assign(static_cast<"
                    << kind << "&&>(o." << field << "));\n";
            } else if (declares_copy(module_index, elements[i])) {
                out << "        " << field << ".m_assign(o." << field
                    << ");\n";
            } else {
                out << "        " << field << " = o." << field << ";\n";
            }
        }

        out << "    }\n";
    }

    out << "};\n\n";
}

// what a value of this type needs written before it can be held: a class or
// an enum, a tuple, or an array of either
void Emitter::complete(u32 module_index, u32 type) {
    TypeTable* types = compilation->get_module(module_index)->get_types();
    Type* entry = types->get_type(type);

    switch ((TypeKind) entry->kind) {
    case TYPE_NAMED: {
        Module* owner = compilation->get_module(entry->module);

        emit_type(entry->module,
                  owner->get_symbols()->get_candidate(entry->subject)->ast_node);
        return;
    }

    case TYPE_TUPLE:
        emit_tuple(module_index, type);
        return;

    case TYPE_ARRAY:
        complete(module_index, types->get_argument(entry->first_argument));
        return;

    default:
        return;
    }
}

// whether a type names nothing a generic left unbound. A generic's own body
// is typed with its parameters, and a tuple of those is in the table too
// The comparisons two tuples come to, one per path down to something that is
// not a tuple: 'l.e0 == r.e0', 'l.e1.e0 == r.e1.e0'. The typer refused every
// '==' that would reach an element with no comparison, so each has one. A
// class is compared by the 'operator==' it wrote, which record 0034 emits as
// a method, with the const_cast a tagged union's '__equals' writes for the
// same reason: Haard has no 'const' (record 0029)
void Emitter::equality_of(u32 module_index, u32 type, const std::string& left,
                          const std::string& right,
                          std::vector<std::string>& paths) {
    TypeTable* types = compilation->get_module(module_index)->get_types();
    std::vector<u32> elements = types->get_arguments(types->value_of(type));

    for (u32 i = 0; i < elements.size(); i++) {
        std::string field = "e" + std::to_string(i);
        u32 value = types->value_of(elements[i]);

        if (types->get_type(value)->kind == TYPE_TUPLE) {
            equality_of(module_index, value, left + field + ".",
                        right + field + ".", paths);
            continue;
        }

        paths.push_back(
            element_equality(module_index, value, left + field, right + field));
    }
}

std::string Emitter::element_equality(u32 module_index, u32 type,
                                      const std::string& field,
                                      const std::string& other) {
    TypeTable* types = compilation->get_module(module_index)->get_types();
    u32 value = types->value_of(type);
    Type* entry = types->get_type(value);

    switch ((TypeKind) entry->kind) {
    case TYPE_NAMED: {
        Module* owner = compilation->get_module(entry->module);
        u32 declaration =
            owner->get_symbols()->get_candidate(entry->subject)->ast_node;

        if (kind_of(entry->module, declaration) == AST_ENUM) {
            std::string why;

            if (!carries_a_payload(entry->module, declaration)) {
                return field + " == " + other;
            }

            return union_compares(entry->module, declaration, why)
                       ? field + ".__equals(" + other + ")"
                       : "";
        }

        u32 compare = member_named(entry->module, declaration, "operator==");

        if (compare == 0) {
            return "";
        }

        std::string kind = declare(module_index, value, "");

        return "const_cast<" + kind + "&>(" + field + ")."
             + name_of(entry->module, compare) + "(const_cast<" + kind
             + "&>(" + other + "))";
    }

    default:
        break;
    }

    return field + " == " + other;
}

// whether a value of this type is moved by something other than its copy: a
// class with a move 'init', or a tuple holding one by value
bool Emitter::moves(u32 module_index, u32 type) {
    TypeTable* types = compilation->get_module(module_index)->get_types();
    Type* entry = types->get_type(type);

    if (entry->kind == TYPE_TUPLE) {
        return tuple_moves(module_index, type);
    }

    if (entry->kind != TYPE_NAMED) {
        return false;
    }

    u32 declaration = compilation->get_module(entry->module)->get_symbols()
                          ->get_candidate(entry->subject)->ast_node;

    return kind_of(entry->module, declaration) != AST_ENUM
        && move_init_of(entry->module, declaration) != 0;
}

bool Emitter::tuple_moves(u32 module_index, u32 type) {
    for (u32 one : compilation->get_module(module_index)->get_types()
                       ->get_arguments(type)) {
        if (moves(module_index, one)) {
            return true;
        }
    }

    return false;
}

// one element of '__move', read out of 'held'
std::string Emitter::moved_element(u32 module_index, u32 type,
                                   const std::string& held) {
    TypeTable* types = compilation->get_module(module_index)->get_types();
    Type* entry = types->get_type(type);

    if (!moves(module_index, type)) {
        return held;
    }

    std::string name = declare(module_index, type, "");

    if (entry->kind == TYPE_TUPLE) {
        return name + "::__move(" + held + ")";
    }

    return name + "(__haard_move(), static_cast<" + name + "&&>(" + held + "))";
}

bool Emitter::is_concrete(u32 module_index, u32 type) {
    TypeTable* types = compilation->get_module(module_index)->get_types();

    if (types->get_type(type)->kind == TYPE_GENERIC) {
        return false;
    }

    for (u32 one : types->get_arguments(type)) {
        if (!is_concrete(module_index, one)) {
            return false;
        }
    }

    return true;
}

std::string Emitter::tuple_type_name(u32 module_index, u32 type) {
    return "h_tup_" + mangle_type(module_index, type);
}

// An enum is a C++ 'enum class' over the smallest unsigned width that holds
// its largest tag (Hadley, 2026-10-20, so it matches the IR): scoped, so a
// variant's name cannot collide with anything, and with **no implicit
// conversion to an integer**, which is record 0018's rule arriving in the
// emitted code for free.
//
// A variant that carries a payload is not written yet -- that is the tagged
// union half, and it is refused by name rather than emitted as something else
void Emitter::emit_enum(u32 module_index, u32 declaration) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    u32 candidate = table->candidate_of(declaration);
    AstQuery query;

    if (candidate == 0) {
        return;
    }

    query.set_module(module);

    if (carries_a_payload(module_index, declaration)) {
        emit_tagged_union(module_index, declaration, candidate);
        return;
    }

    out << "enum class " << name_of(module_index, candidate) << " : "
        << tag_type(module_index, declaration) << " {\n";

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        u32 named = table->candidate_of(member);

        out << "    "
            << (named == 0 ? query.get_declaration_name(member)
                           : name_of(module_index, named));

        u32 value = query.get_binding_expression(member);

        if (value != 0) {
            out << " = ";
            emit_expression(module_index, value);
        }

        out << ",\n";
    }

    out << "};\n\n";
}

// whether any variant of this enum carries something, which is what decides
// between the two shapes: a plain 'enum class' when none does, and a tagged
// union when one does. The author writes one declaration either way, which is
// what every language with a sum type does and the reason the payload-free
// enum costs nothing
//
// And an enum that writes a **method** takes the struct shape too, payload or
// not (Hadley, 2026-09-30): a C++ 'enum class' can hold no member function,
// and a method is a member of the value
bool Emitter::carries_a_payload(u32 module_index, u32 declaration) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    if (query.get_members(declaration).size()
        != query.get_variants(declaration).size()) {
        return true;
    }

    return holds_a_payload(module_index, declaration);
}

// whether a variant carries something -- the struct needs its union only then
bool Emitter::holds_a_payload(u32 module_index, u32 declaration) {
    AstQuery query;

    query.set_module(compilation->get_module(module_index));

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) == AST_FIELD
            && query.get_written_type(member) != 0) {
            return true;
        }
    }

    return false;
}

// The tagged union, which is what an enum is when a variant carries
// something:
//
//     struct Action {
//         int32_t tag;
//         union {
//             struct { int32_t _0; int32_t _1; } Click;
//         };
//     };
//
//     Action Action_Idle() { Action made; made.tag = 0; return made; }
//     Action Action_Click(int32_t a0, int32_t a1) { ... }
//
// A **maker per variant** rather than a designated initialiser, because that
// is C++20 and this emits C++17 -- and because a call to one is what
// 'Action.Click(10, 20)' already is, so nothing in the expression side had to
// learn a new shape.
//
// The payload is **flattened**: a tuple of two is two fields and two
// arguments, which is what the constructor's signature says and what Rust
// gives a tuple variant
void Emitter::emit_tagged_union(u32 module_index, u32 declaration,
                                u32 candidate) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    AstQuery query;
    std::string name = name_of(module_index, candidate);

    query.set_module(module);

    out << "struct " << name << " {\n";
    out << "    " << tag_type(module_index, declaration) << " tag;\n";

    // an enum here only for its methods carries nothing, and C++ has no
    // union of nothing
    bool payload = holds_a_payload(module_index, declaration);

    if (payload) {
        out << "    union {\n";
    }

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD
            || query.get_written_type(member) == 0) {
            continue;
        }

        std::vector<u32> carried = payload_of(module_index, member);
        u32 named = table->candidate_of(member);

        out << "        struct {";

        for (u32 i = 0; i < carried.size(); i++) {
            out << " " << declare(module_index, carried[i],
                                  "_" + std::to_string(i)) << ";";
        }

        out << " } " << name_of(module_index, named) << ";\n";
    }

    if (payload) {
        out << "    };\n";
    }

    out << "\n";

    // Hadley, 2026-09-30: an enum may write methods, and they are a struct's
    // -- never virtual, since nothing derives from an enum (record 0065)
    indentation++;

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) == AST_FUNCTION
            && !is_generic(module_index, member)) {
            emit_method_declaration(module_index, member, false);
        }
    }

    indentation--;

    // Every tagged union carries its own comparison: two of them are equal
    // when they are the same variant carrying the same things, and C++ has no
    // '==' for a struct with a union in it
    emit_union_equality(module_index, declaration, name);

    // And a union whose members are classes has **no** default constructor,
    // destructor or copy either: C++ deletes all three, because it cannot know
    // which member is alive. The tag knows, so the struct writes them.
    //
    // None of that is generated when no variant carries a class: the union is
    // then trivially copyable and C++'s own answers are the right ones
    if (holds_a_class(module_index, declaration)) {
        emit_union_lifetime(module_index, declaration, name);
    }

    out << "};\n\n";

    // and one maker per variant, payload or not: a variant is a value of the
    // enum and this is how one comes into being
    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        std::vector<u32> carried = payload_of(module_index, member);
        u32 named = table->candidate_of(member);
        std::string maker = name + "_" + name_of(module_index, named);

        std::vector<u32> defaults = defaults_of(module_index, member,
                                                carried.size());

        out << name << " " << maker << "(";

        for (u32 i = 0; i < carried.size(); i++) {
            out << (i > 0 ? ", " : "")
                << declare(module_index, carried[i], "a" + std::to_string(i));

            // Record 0043's default payload, carried into the C++ the way a
            // parameter's default already is: 'Action.Move' with nothing
            // written is the maker called with none
            if (i < defaults.size()) {
                out << " = ";
                emit_expression(module_index, defaults[i]);
            }
        }

        out << ") {\n";
        out << "    " << name << " made;\n";
        out << "    made.tag = " << tag_of(module_index, declaration, member)
            << ";\n";

        for (u32 i = 0; i < carried.size(); i++) {
            std::string held = name_of(module_index, named);

            // a class member of the union is not alive until it is
            // constructed, and 'made' was born with the tag of the first
            // variant and nothing built
            if (module->get_types()->get_type(carried[i])->kind
                == TYPE_NAMED) {
                out << "    new (&made." << held << "._" << i << ") "
                    << declare(module_index, carried[i], "") << "(a" << i
                    << ");\n";
                continue;
            }

            out << "    made." << held << "._" << i << " = a" << i << ";\n";
        }

        out << "    return made;\n";
        out << "}\n\n";
    }
}

// The number a variant's tag holds: the C rule, a counter that an explicitly
// written value resets. It is asked in two places -- the maker that sets it
// and the case label that tests it -- and both have to say the same thing,
// which is why it is one function.
//
// A written value on a variant that CARRIES something is not a tag: it is a
// default payload, which is not written yet
std::string Emitter::tag_type(u32 module_index, u32 declaration) {
    AstQuery query;

    query.set_module(compilation->get_module(module_index));

    u32 largest = query.get_largest_tag(declaration);

    return largest <= 0xff ? "uint8_t" : largest <= 0xffff ? "uint16_t"
                                                           : "uint32_t";
}

u32 Emitter::tag_of(u32 module_index, u32 declaration, u32 wanted) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;
    u32 tag = 0;

    query.set_module(module);

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        u32 value = query.get_binding_expression(member);

        if (value != 0 && query.get_written_type(member) == 0) {
            u64 written = 0;

            if (kind_of(module_index, value) != AST_INTEGER_LITERAL
                || !integer_value(text_of(module_index, value), written)) {
                fail("the tag of '" + query.get_declaration_name(member)
                     + "' is not a written number");
                return 0;
            }

            tag = (u32) written;
        }

        if (member == wanted) {
            return tag;
        }

        tag++;
    }

    return tag;
}

// whether any variant of this enum carries a class, which is what makes the
// union's lifetime the struct's business
bool Emitter::holds_a_class(u32 module_index, u32 declaration) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        for (u32 one : payload_of(module_index, member)) {
            if (module->get_types()->get_type(one)->kind == TYPE_NAMED) {
                return true;
            }
        }
    }

    return false;
}

// Whether two of this enum can be compared at all: a payload that is a class
// is compared by the 'operator==' it wrote, and a class that wrote none leaves
// nothing to compare it with. The reason comes back in words, because the
// place it is worth saying is the comparison and not the declaration
bool Emitter::union_compares(u32 module_index, u32 declaration,
                             std::string& why) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        for (u32 carried : payload_of(module_index, member)) {
            Type* entry = module->get_types()->get_type(carried);

            if (entry->kind != TYPE_NAMED) {
                continue;
            }

            Module* owner = compilation->get_module(entry->module);
            u32 candidate = owner->get_symbols()
                                ->get_candidate(entry->subject)->ast_node;

            if (member_named(entry->module, candidate, "operator==") == 0) {
                why = "'" + query.get_declaration_name(member) + "' carries "
                    + declare(module_index, carried, "")
                    + ", which has no 'operator==', so two of this enum "
                      "cannot be compared";

                return false;
            }
        }
    }

    return true;
}

// The four C++ writes for a union it cannot reason about, plus the two the
// tag makes possible: '__clear' destroys the member that is alive and
// '__copy' constructs the one the other value had.
//
// 'm_assign' and not a C++ 'operator=', which is record 0034's rule and the
// same shape a class gets (record 0031): destroy first, then copy
void Emitter::emit_union_equality(u32 module_index, u32 declaration,
                                  const std::string& name) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    AstQuery query;
    std::string why;

    query.set_module(module);

    // An enum carrying a class that cannot be compared simply has no
    // '__equals'. It is still a perfectly good enum -- it is built, matched
    // and destroyed like any other -- and only **comparing** two of them is
    // out of reach, so that is where the diagnostic belongs
    if (!union_compares(module_index, declaration, why)) {
        return;
    }

    // Two of these are equal when they are the same variant carrying the same
    // things. A payload compares with '==', which is the class's own when it
    // is one
    out << "    bool __equals(const " << name << "& other) const {\n";
    out << "        if (tag != other.tag) {\n";
    out << "            return false;\n";
    out << "        }\n";
    out << "        switch (tag) {\n";

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        std::vector<u32> carried = payload_of(module_index, member);

        if (carried.size() == 0) {
            continue;
        }

        std::string held = name_of(module_index, table->candidate_of(member));

        out << "        case " << tag_of(module_index, declaration, member)
            << ":\n";
        out << "            return ";

        for (u32 i = 0; i < carried.size(); i++) {
            out << (i > 0 ? " && " : "");

            Type* entry = module->get_types()->get_type(carried[i]);

            // a class is compared by the 'operator==' it wrote, which record
            // 0034 emits as a method and not as C++'s own operator -- and the
            // const_cast is the one record 0031 already writes, for the same
            // reason: Haard has no 'const' to put on the parameter
            if (entry->kind == TYPE_NAMED) {
                Module* owner = compilation->get_module(entry->module);
                u32 candidate = owner->get_symbols()
                                    ->get_candidate(entry->subject)->ast_node;
                u32 compare = member_named(entry->module, candidate,
                                           "operator==");
                std::string kind = declare(module_index, carried[i], "");

                out << "const_cast<" << kind << "&>(" << held << "._" << i
                    << ")." << name_of(entry->module, compare) << "(const_cast<"
                    << kind << "&>(other." << held << "._" << i << "))";
                continue;
            }

            out << held << "._" << i << " == other." << held << "._" << i;
        }

        out << ";\n";
    }

    // every variant that carries nothing is the same as itself
    out << "        default:\n            return true;\n";
    out << "        }\n";
    out << "    }\n";

}

void Emitter::emit_union_lifetime(u32 module_index, u32 declaration,
                                  const std::string& name) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    AstQuery query;

    query.set_module(module);

    out << "    " << name << "() { tag = 0; }\n";
    out << "    " << name << "(const " << name << "& other) { __copy(other); }\n";
    out << "    ~" << name << "() { __clear(); }\n";
    out << "    void m_assign(" << name << "& other) {\n";
    out << "        if (this == &other) {\n            return;\n        }\n";
    out << "        __clear();\n";
    out << "        __copy(other);\n";
    out << "    }\n";

    // what is alive is what the tag says, and only a class has anything to
    // destroy
    out << "    void __clear() {\n";
    out << "        switch (tag) {\n";

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        std::vector<u32> carried = payload_of(module_index, member);
        std::string held = name_of(module_index, table->candidate_of(member));
        bool wrote = false;

        for (u32 i = 0; i < carried.size(); i++) {
            if (module->get_types()->get_type(carried[i])->kind != TYPE_NAMED) {
                continue;
            }

            if (!wrote) {
                out << "        case " << tag_of(module_index, declaration,
                                                 member) << ":\n";
                wrote = true;
            }

            out << "            " << held << "._" << i << ".~"
                << declare(module_index, carried[i], "") << "();\n";
        }

        if (wrote) {
            out << "            break;\n";
        }
    }

    out << "        default:\n            break;\n";
    out << "        }\n";
    out << "    }\n";

    out << "    void __copy(const " << name << "& other) {\n";
    out << "        tag = other.tag;\n";
    out << "        switch (tag) {\n";

    for (u32 member : query.get_variants(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        std::vector<u32> carried = payload_of(module_index, member);

        if (carried.size() == 0) {
            continue;
        }

        std::string held = name_of(module_index, table->candidate_of(member));

        out << "        case " << tag_of(module_index, declaration, member)
            << ":\n";

        for (u32 i = 0; i < carried.size(); i++) {
            std::string kind = declare(module_index, carried[i], "");

            if (module->get_types()->get_type(carried[i])->kind
                != TYPE_NAMED) {
                out << "            " << held << "._" << i << " = other."
                    << held << "._" << i << ";\n";
                continue;
            }

            // const_cast for the reason record 0031 gives: Haard has no
            // 'const' to write on a copy's parameter, and C++ wants one to
            // bind the other value here
            out << "            new (&" << held << "._" << i << ") " << kind
                << "(const_cast<" << kind << "&>(other." << held << "._" << i
                << "));\n";
        }

        out << "            break;\n";
    }

    out << "        default:\n            break;\n";
    out << "        }\n";
    out << "    }\n";
}

// The default payload of a variant, one expression per thing it carries. It is
// written as a tuple when the payload is one -- 'Move : (i32, i32) = (0, 0)'
// -- and as itself when the variant carries one thing, which is the same shape
// the payload's own type is written in.
//
// Empty when there is no default, and empty with a complaint when what was
// written is not one value per thing carried: a name of a tuple would be, and
// a tuple is not something this back end can take apart
std::vector<u32> Emitter::defaults_of(u32 module_index, u32 member,
                                      u32 carries) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;
    std::vector<u32> written;

    query.set_module(module);

    u32 value = query.get_binding_expression(member);

    if (value == 0 || carries == 0) {
        return written;
    }

    if (carries == 1 && kind_of(module_index, value) != AST_TUPLE) {
        written.push_back(value);

        return written;
    }

    if (kind_of(module_index, value) == AST_TUPLE) {
        for (u32 child = child_of(module_index, value, 0); child != 0;
             child = module->get_ast()->get_node(child)->get_sibling()) {
            written.push_back(child);
        }
    }

    if (written.size() != carries) {
        fail("the default payload of '" + query.get_declaration_name(member)
             + "' is not one value per thing it carries");
        written.clear();
    }

    return written;
}

// What a variant carries, read off the type its candidate was given: a
// constructor's parameters, which is the payload already flattened by the
// type phase. Empty for a variant that carries nothing
std::vector<u32> Emitter::payload_of(u32 module_index, u32 member) {
    Module* module = compilation->get_module(module_index);
    u32 candidate = module->get_symbols()->candidate_of(member);
    std::vector<u32> carried;

    if (candidate == 0) {
        return carried;
    }

    u32 signature = module->get_symbols()->get_candidate(candidate)->type;

    if (signature == INVALID_TYPE
        || module->get_types()->get_type(signature)->kind != TYPE_FUNCTION) {
        return carried;
    }

    carried = module->get_types()->get_arguments(signature);

    // the return type is the last one, per record 0016, and here it is the
    // enum itself
    carried.pop_back();

    return carried;
}

void Emitter::emit_type(u32 module_index, u32 declaration) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    u32 candidate = table->candidate_of(declaration);
    std::pair<u32, u32> key(module_index, declaration);
    AstQuery query;

    if (candidate == 0 || emitted.count(key) > 0) {
        return;
    }

    // a type that needs itself complete has no size, and emitting it would be
    // a C++ error about a line nobody wrote
    if (emitting.count(key) > 0) {
        query.set_module(module);
        fail("'" + query.get_declaration_name(declaration)
             + "' needs its own definition to be complete");
        return;
    }

    emitting.insert(key);
    query.set_module(module);

    // An enum is the same walk with a smaller answer: what it needs complete
    // is whatever its variants **carry**, since the union holds those by
    // value. A payload-free one needs nothing and could have been written
    // first; going through here anyway is what keeps one order for everything
    if (kind_of(module_index, declaration) == AST_ENUM) {
        for (u32 member : query.get_members(declaration)) {
            if (kind_of(module_index, member) != AST_FIELD) {
                continue;
            }

            for (u32 one : payload_of(module_index, member)) {
                Type* entry = module->get_types()->get_type(one);

                if (entry->kind != TYPE_NAMED) {
                    continue;
                }

                emit_type(entry->module, compilation->get_module(entry->module)
                                             ->get_symbols()
                                             ->get_candidate(entry->subject)
                                             ->ast_node);
            }
        }

        emitting.erase(key);
        emitted.insert(key);
        emit_enum(module_index, declaration);

        return;
    }

    u32 base = table->get_candidate(candidate)->super;
    std::string inherits;

    if (base != INVALID_TYPE) {
        Type* entry = module->get_types()->get_type(base);

        if (entry->kind != TYPE_NAMED) {
            fail("a base that is not a class");
            emitting.erase(key);
            return;
        }

        Module* owner = compilation->get_module(entry->module);
        u32 above = owner->get_symbols()->get_candidate(entry->subject)->ast_node;

        emit_type(entry->module, above);

        inherits = " : public " + name_of(entry->module, entry->subject);
    }

    // and every field held by value, for the same reason the base is
    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        u32 type = declared_type(module_index, member);

        if (type == INVALID_TYPE) {
            continue;
        }

        Type* entry = module->get_types()->get_type(type);

        if (entry->kind == TYPE_NAMED) {
            Module* owner = compilation->get_module(entry->module);
            u32 held =
                owner->get_symbols()->get_candidate(entry->subject)->ast_node;

            emit_type(entry->module, held);
        } else if (entry->kind == TYPE_TUPLE) {
            emit_tuple(module_index, type);
        }
    }

    emitting.erase(key);
    emitted.insert(key);

    if (error.size() > 0) {
        return;
    }

    // Record 0064: a union is C's, written as C++'s own. The front end
    // refused a base, a derived class and every field with a lifetime, so
    // what is left is a C++ union C++ accepts
    bool is_union = kind_of(module_index, declaration) == AST_UNION;

    out << (is_union ? "union " : "struct ") << name_of(module_index, candidate)
        << inherits << " {\n";
    indentation++;

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) == AST_FIELD) {
            emit_field(module_index, member);
        } else if (kind_of(module_index, member) == AST_FUNCTION
                   && !is_generic(module_index, member)) {
            // Record 0055. A generic METHOD is skipped for the same reason a
            // generic class is: it is not a method, it is what one is made
            // from, and its clones are members of this same body -- appended
            // by the instantiator, so this loop reaches them here
            emit_method_declaration(
                module_index, member,
                kind_of(module_index, declaration) == AST_CLASS);
        }
    }

    emit_structors(module_index, declaration, name_of(module_index, candidate),
                   false);

    indentation--;
    out << "};\n\n";
}

void Emitter::emit_field(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    u32 candidate = module->get_symbols()->candidate_of(node);
    AstQuery query;

    if (candidate == 0) {
        return;
    }

    query.set_module(module);

    u32 expression = query.get_binding_expression(node);

    out << std::string(indentation * 4, ' ')
        << declare(module_index, declared_type(module_index, node),
                   name_of(module_index, candidate));

    // Record 0026: a field with no value written is **not initialised**, the
    // way C and C++ leave one, and a field with one is. Writing it here rather
    // than in each constructor is what makes it hold for all of them and for
    // the implicit one a class with no 'init' gets
    if (expression != 0) {
        out << " = ";
        emit_expression(module_index, expression);
    }

    out << ";\n";
}

// Declared inside the class and defined outside it, which is what lets a body
// call anything at all: by the time the bodies are written every prototype is
// in front of them.
//
// Virtual, always. Hadley, 2026-09-02: every method is virtual and there is no
// keyword, so the C++ has to say what the language does not
void Emitter::emit_method_declaration(u32 module, u32 node,
                                      bool dispatched) {
    u32 candidate = compilation->get_module(module)->get_symbols()
                        ->candidate_of(node);

    if (candidate == 0) {
        return;
    }

    out << std::string(indentation * 4, ' ') << (dispatched ? "virtual " : "");
    emit_signature(module, node, name_of(module, candidate), true);
    out << ";\n";
}

void Emitter::emit_signature(u32 module_index, u32 node,
                             const std::string& name, bool defaults) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    u32 candidate = table->candidate_of(node);
    u32 signature = candidate == 0 ? INVALID_TYPE
                                   : table->get_candidate(candidate)->type;
    AstQuery query;

    if (signature == INVALID_TYPE) {
        fail("a signature that was never built");
        return;
    }

    std::vector<u32> written = module->get_types()->get_arguments(signature);

    query.set_module(module);
    out << type_name(module_index, written.back()) << " " << name;
    emit_parameters(module_index, node, defaults);
}

// 'defaults' is false for a definition written outside its class, because C++
// takes a default argument once and at the declaration -- repeating it is an
// error. Record 0012 makes arity a range, so dropping the default altogether
// would turn a call the language allows into one C++ has no function for
void Emitter::emit_parameters(u32 module_index, u32 node, bool defaults) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;
    std::vector<u32> params;

    query.set_module(module);
    params = query.get_params(node);
    out << "(";

    for (u32 i = 0; i < params.size(); i++) {
        u32 parameter = module->get_symbols()->candidate_of(params[i]);
        u32 value = query.get_binding_expression(params[i]);

        out << (i > 0 ? ", " : "")
            << declare(module_index, declared_type(module_index, params[i]),
                       parameter == 0 ? "" : name_of(module_index, parameter));

        if (defaults && value != 0) {
            out << " = ";
            emit_expression(module_index, value);
        }
    }

    out << ")";
}

// the same list as names alone, for a constructor handing what it was given
// straight to the 'init' that is its body
void Emitter::emit_argument_names(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;
    std::vector<u32> params;

    query.set_module(module);
    params = query.get_params(node);
    out << "(";

    for (u32 i = 0; i < params.size(); i++) {
        u32 parameter = module->get_symbols()->candidate_of(params[i]);
        std::string name = parameter == 0 ? "" : name_of(module_index, parameter);
        u32 type = declared_type(module_index, params[i]);

        // a 'T&&' parameter is a place once it has a name, in C++ as in
        // Haard, and handing it on as a 'T&&' is saying so again
        if (type != INVALID_TYPE
            && module->get_types()->get_type(type)->kind
                   == TYPE_MOVE_REFERENCE) {
            name = "static_cast<" + type_name(module_index, type) + ">("
                 + name + ")";
        }

        out << (i > 0 ? ", " : "") << name;
    }

    out << ")";
}

// Whether this member is the class's MOVE 'init': an 'init' whose one
// parameter is a 'T&&' of this very class, the way the copy 'init' is the one
// whose parameter is a T or a T& (record 0031)
bool Emitter::is_move_init(u32 module_index, u32 declaration, u32 member) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    if (kind_of(module_index, member) != AST_FUNCTION
        || query.get_declaration_name(member) != "init"
        || query.get_params(member).size() != 1) {
        return false;
    }

    u32 type = declared_type(module_index, query.get_params(member)[0]);
    TypeTable* types = module->get_types();

    if (type == INVALID_TYPE
        || types->get_type(type)->kind != TYPE_MOVE_REFERENCE) {
        return false;
    }

    Type* inside = types->get_type(types->value_of(type));

    return inside->kind == TYPE_NAMED && inside->module == module_index
        && inside->subject == module->get_symbols()->candidate_of(declaration);
}

u32 Emitter::move_init_of(u32 module_index, u32 declaration) {
    AstQuery query;

    query.set_module(compilation->get_module(module_index));

    for (u32 member : query.get_members(declaration)) {
        if (is_move_init(module_index, declaration, member)) {
            return member;
        }
    }

    return 0;
}

// Where a value of a class is BUILT from a 'T&&' -- an argument, a binding, a
// return, a conversion -- and the class has a move 'init', that 'init' is
// written out by its tag. Without one it is the copy, which is what C++ picks
// on its own from the same text, so nothing is written here for it
bool Emitter::emit_moved(u32 module_index, u32 holder, u32 wanted, u32 node) {
    u32 given = type_at(module_index, node);

    if (wanted == INVALID_TYPE || given == INVALID_TYPE) {
        return false;
    }

    TypeTable* there = compilation->get_module(holder)->get_types();
    TypeTable* here = compilation->get_module(module_index)->get_types();

    if (here->get_type(given)->kind != TYPE_MOVE_REFERENCE
        || there->get_type(wanted)->kind == TYPE_REFERENCE
        || there->get_type(wanted)->kind == TYPE_MOVE_REFERENCE) {
        return false;
    }

    Type* entry = there->get_type(wanted);

    // record 0067: a tuple is moved element by element, by its '__move',
    // which takes the place the '&&' was written in front of
    if (entry->kind == TYPE_TUPLE) {
        if (!tuple_moves(holder, wanted)) {
            return false;
        }

        out << declare(holder, wanted, "") << "::__move(";
        emit_expression(module_index, kind_of(module_index, node) == AST_MOVE
                                          ? child_of(module_index, node, 0)
                                          : node);
        out << ")";

        return true;
    }

    if (entry->kind != TYPE_NAMED) {
        return false;
    }

    u32 declaration = compilation->get_module(entry->module)->get_symbols()
                          ->get_candidate(entry->subject)->ast_node;

    if (move_init_of(entry->module, declaration) == 0) {
        return false;
    }

    out << name_of(entry->module, entry->subject) << "(__haard_move(), ";
    emit_expression(module_index, node);
    out << ")";

    return true;
}

// Record 0026: the constructor and the destructor are the methods 'init' and
// 'destroy', by convention and not by keyword, so they are emitted **twice**.
// Once as ordinary methods, because they are ordinary methods and 'c.init(5)'
// is a call anyone may write; and once as a C++ constructor and destructor
// whose whole body is a qualified call to them.
//
// Qualified, and that matters: a virtual call from inside a constructor
// reaches the class being built and not the one that will exist, which is a
// C++ trap. Naming the class means the call is exactly the one this class
// wrote, and the base's own constructor has already run its own
// Whether this class writes an 'init' that **answers to no arguments**, which
// is the one a derived class binds to for free.
//
// Not 'takes no parameters': record 0012 makes arity a range, so an
// 'init(@count : i32 = 3)' answers to none as well, and the emitter writes it
// with the default so C++ agrees. Counting written parameters instead of
// required ones added a second do-nothing constructor beside it, and the two
// were ambiguous -- which deleted the implicit default of every class derived
// from it, in C++ and not in Haard
bool Emitter::declares_a_nullary_init(u32 module_index, u32 declaration) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) != AST_FUNCTION
            || query.get_declaration_name(member) != "init") {
            continue;
        }

        u32 required = 0;

        for (u32 param : query.get_params(member)) {
            if (query.get_binding_expression(param) == 0) {
                required++;
            }
        }

        if (required == 0) {
            return true;
        }
    }

    return false;
}

void Emitter::emit_structors(u32 module_index, u32 declaration,
                             const std::string& holder, bool bodies) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) != AST_FUNCTION
            || query.get_declaration_name(member) != "init") {
            continue;
        }

        u32 candidate = module->get_symbols()->candidate_of(member);

        if (candidate == 0) {
            continue;
        }

        // Hadley, 2026-09-30: the move 'init' runs where '&&x' was written
        // and nowhere else. A C++ move constructor would be picked by g++ on
        // its own -- returning a local, building from a temporary -- so this
        // one takes a tag first, which no C++ rule will ever supply, and the
        // places that move write it out: 'Holder(__haard_move(), ...)'
        if (is_move_init(module_index, declaration, member)) {
            u32 parameter = query.get_params(member)[0];
            u32 named = module->get_symbols()->candidate_of(parameter);
            std::string declared =
                declare(module_index, declared_type(module_index, parameter),
                        named == 0 ? "" : name_of(module_index, named));

            needs_move_tag = true;

            if (!bodies) {
                line(holder + "(__haard_move, " + declared + ");");
                continue;
            }

            out << holder << "::" << holder << "(__haard_move, " << declared
                << ") {\n    this->" << holder << "::"
                << name_of(module_index, candidate);
            emit_argument_names(module_index, member);
            out << ";\n}\n\n";
            continue;
        }

        if (!bodies) {
            out << std::string(indentation * 4, ' ') << holder;
            emit_parameters(module_index, member, true);
            out << ";\n";
            continue;
        }

        out << holder << "::" << holder;
        emit_parameters(module_index, member, false);
        out << " {\n    this->" << holder << "::"
            << name_of(module_index, candidate);
        emit_argument_names(module_index, member);
        out << ";\n}\n\n";
    }

    // Every class gets one, and it is virtual whether or not the class wrote
    // a 'destroy': a pointer to a base is how a program holds an object, and
    // deleting through one without a virtual destructor runs the wrong code
    // -- silently, and only sometimes
    u32 destroy = member_named(module_index, declaration, "destroy");

    // 'copy' is the third of record 0026's family and record 0031's subject:
    // a class that says how to copy itself gets a C++ copy constructor and a
    // copy assignment, both of them a call to it.
    //
    // Assignment destroys first. 'copy' is written as *become a copy of that*,
    // by a class that holds nothing yet, so an assignment has to put the class
    // back into that state before calling it -- and the guard is for 'a = a',
    // which would otherwise free what it is about to read
    u32 copy = copy_init_of(module_index, declaration);

    // Record 0053. A class whose every 'init' takes an argument declares no
    // C++ default constructor, so a class derived from it could not be built
    // at all -- C++ builds the base sub-object before the derived body runs,
    // and 'super(...)' is what fills it in afterwards. This is the empty one
    // it binds to, and leaving the fields alone is exactly record 0026's rule
    // about a field with no value written
    if (member_named(module_index, declaration, "init") != 0
        && !declares_a_nullary_init(module_index, declaration)) {
        if (bodies) {
            out << holder << "::" << holder << "() {\n}\n\n";
        } else {
            line(holder + "();");
        }
    }

    u32 moving = move_init_of(module_index, declaration);

    if (!bodies) {
        if (moving != 0) {
            line("void m_move_assign(" + holder + "&& other);");
        }

        if (copy != 0) {
            // Declaring a constructor is what takes C++'s implicit default
            // one away, and record 0026 leans on that one: a class with no
            // 'init' is built with no arguments and its fields are left
            // uninitialised. So a class that writes a 'copy' and no 'init'
            // lost the ability to be built at all -- 'let p : Pair<i32>'
            // stopped compiling, in C++ and not in Haard, which is the worst
            // place for it. Found by a generic that names itself
            if (member_named(module_index, declaration, "init") == 0) {
                line(holder + "() = default;");
            }

            line(holder + "(const " + holder + "& other);");

            // NOT a C++ 'operator=', since 2026-09-06. Record 0034's rule --
            // the emitter must not lean on C++ having the feature -- was
            // surviving in the compiler's own emission, and an assignment
            // between two class values leaned on it. It is an ordinary method
            // now and 'a = b' is a call to it.
            //
            // It is not 'm_copy' either, though that is what an assignment
            // means at first glance: record 0031 has an assignment **destroy
            // first**, and calling the copy alone would leak whatever the
            // target held
            line("void m_assign(" + holder + "& other);");
        }

        // Record 0031 through composition: see 'assigns_by_field'
        if (copy == 0 && assigns_by_field(module_index, declaration)) {
            line("void m_assign(" + holder + "& other);");
        }

        // A struct or a union ends only when it says how, and never
        // virtually: a struct has no vtable (record 0065), C++ lets a union
        // hold no virtual method, and either one with a destructor could no
        // longer be the field of a union (record 0064)
        if (kind_of(module_index, declaration) == AST_CLASS) {
            line("virtual ~" + holder + "();");
        } else if (destroy != 0) {
            line("~" + holder + "();");
        }

        return;
    }

    if (copy == 0 && assigns_by_field(module_index, declaration)) {
        emit_assignment_by_field(module_index, declaration, holder);
    }

    // 'y = &&x': destroy, then the move 'init' -- record 0031's assignment
    // with the move in the place of the copy
    if (moving != 0) {
        out << "void " << holder << "::m_move_assign(" << holder
            << "&& other) {\n"
            << "    if (this == &other) {\n        return;\n    }\n\n";

        if (destroy != 0) {
            out << "    this->" << holder << "::"
                << name_of(module_index, destroy) << "();\n";
        }

        out << "    this->" << holder << "::"
            << name_of(module_index,
                       module->get_symbols()->candidate_of(moving))
            << "(static_cast<" << holder << "&&>(other));\n}\n\n";
    }

    if (copy != 0) {
        // const_cast because Haard has no 'const' to write on the parameter
        // (record 0029, deferred), while C++ wants one here or the copy
        // constructor will not bind to a temporary
        std::string call = "this->" + holder + "::"
                         + name_of(module_index, copy) + "(const_cast<"
                         + holder + "&>(other));";

        out << holder << "::" << holder << "(const " << holder
            << "& other) {\n    " << call << "\n}\n\n";

        std::string plain = "this->" + holder + "::"
                          + name_of(module_index, copy) + "(other);";

        out << "void " << holder << "::m_assign(" << holder
            << "& other) {\n"
            << "    if (this == &other) {\n        return;\n    }\n\n";

        if (destroy != 0) {
            out << "    this->" << holder << "::"
                << name_of(module_index, destroy) << "();\n";
        }

        out << "    " << plain << "\n}\n\n";
    }

    if (kind_of(module_index, declaration) != AST_CLASS && destroy == 0) {
        return;
    }

    out << holder << "::~" << holder << "() {\n";

    if (destroy != 0) {
        out << "    this->" << holder << "::"
            << name_of(module_index, destroy) << "();\n";
    }

    out << "}\n\n";
}

// Section three. Every free function, so a body may call one written below it
void Emitter::emit_prototypes() {
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        if (i != compilation->get_support_module()) {
            emit_prototypes_of(i);
        }
    }

    out << "\n";
}

void Emitter::emit_prototypes_of(u32 i) {
    Module* module = compilation->get_module(i);
    AstQuery query;

    query.set_module(module);

    for (u32 function : query.get_functions()) {
        if (is_generic(i, function)) {
            continue;
        }

        u32 candidate = module->get_symbols()->candidate_of(function);

        if (candidate == 0) {
            continue;
        }

        emit_signature(i, function, name_of(i, candidate), true);
        out << ";\n";
    }
}

// Between the prototypes and the bodies, because a global's value may call a
// function and every function is named above by now.
//
// **In source order, and that is a limit worth writing down**: C++ initialises
// what is in one file from the top down, so a global whose value reads another
// declared below it reads that one's zero instead. Haard allows the use, and
// ordering these the way the types are ordered needs a walk over what each
// value reads -- which nothing has asked for yet
void Emitter::emit_globals() {
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        Module* module = compilation->get_module(i);
        AstQuery query;

        query.set_module(module);

        // the same shape a local has, at no indentation: a 'let' holds
        // bindings and each is one declaration. Sharing emit_binding is what
        // keeps 'a binding becomes a C++ declaration' written once
        for (u32 global : query.get_global_variables()) {
            emit_binding(i, global);
        }
    }

    out << "\n";
}

// Section four. Every body, free functions and methods alike, with nothing
// left that could need something below it. The support package's are not
// here: they are written only if the program reached it, which is known once
// these are
void Emitter::emit_bodies() {
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        if (i != compilation->get_support_module()) {
            emit_bodies_of(i);
        }
    }
}

void Emitter::emit_bodies_of(u32 i) {
    Module* module = compilation->get_module(i);
    AstQuery query;

    query.set_module(module);

    for (u32 function : query.get_functions()) {
        if (is_generic(i, function)) {
            continue;
        }

        emit_function_body(i, function, 0);
    }

    for (u32 declaration : query.get_declarations()) {
        AstNodeKind kind = kind_of(i, declaration);

        if (kind != AST_CLASS && kind != AST_STRUCT && kind != AST_UNION
                && kind != AST_ENUM
            || is_generic(i, declaration)) {
            continue;
        }

        for (u32 member : query.get_members(declaration)) {
            if (kind_of(i, member) == AST_FUNCTION && !is_generic(i, member)) {
                emit_function_body(i, member, declaration);
            }
        }

        u32 candidate = module->get_symbols()->candidate_of(declaration);

        if (candidate != 0) {
            emit_structors(i, declaration, name_of(i, candidate), true);
        }
    }
}

void Emitter::emit_function_body(u32 module_index, u32 node, u32 holder) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    u32 candidate = table->candidate_of(node);
    AstQuery query;
    std::string name;

    if (candidate == 0) {
        return;
    }

    query.set_module(module);
    name = name_of(module_index, candidate);

    if (holder != 0) {
        u32 above = table->candidate_of(holder);

        name = name_of(module_index, above) + "::" + name;
    }

    emit_signature(module_index, node, name, false);
    out << " {\n";
    indentation++;
    method_holder = holder;

    u32 signature = table->get_candidate(candidate)->type;

    returning = signature == INVALID_TYPE
                    ? INVALID_TYPE
                    : module->get_types()->get_arguments(signature).back();

    std::string native = native_body(module_index, node);

    if (native.size() > 0) {
        out << std::string(indentation * 4, ' ') << native << "\n";
    } else {
        declare_environments(module_index, query.get_block(node));
        emit_block(module_index, query.get_block(node));
    }

    method_holder = 0;
    returning = INVALID_TYPE;
    indentation--;
    out << "}\n\n";
}

// The floor of Haard's input and output: ten functions whose bodies this
// writes, because nothing in the language can reach a C library.
//
// It is by NAME and inside the module named 'std.low_io', which is the
// cheapest thing that works and is meant to be deleted. Record 0030 says why
// it is not a 'native' keyword: a keyword is a language decision, and what the
// real foreign interface looks like has not been taken. The module is half the
// match so that a '__io_write' written anywhere else is an ordinary function
// with an empty body, not something this quietly takes over -- and the same
// trick already finds 'String' in Coercion.
//
// The module used to be 'std.io'. That name now belongs to 'print' and
// 'println', which are ordinary Haard written on top of these -- the half of
// the library a program actually calls should have the obvious name.
//
// **C's stdio and not C++'s streams**, and the reason is the handle. A 'FILE*'
// is an opaque pointer and is an 'i8*' in Haard with nothing lost; an
// 'std::ofstream' is an object, and Haard cannot name its type, know its size,
// or run its constructor. And 'stdout' is a 'FILE*' too, so one set of
// primitives covers the console and a file alike -- which is what lets a
// 'File' written in Haard print to the terminal.
//
// One character at a time is deliberate. Everything above these ten --
// printing a line, a number, a whole file -- is written in Haard, which is the
// point of stopping here.
std::string Emitter::native_body(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    std::string name = query.get_declaration_name(node);
    std::vector<u32> params = query.get_params(node);

    // record 0084's intrinsics: a float's bits through memory C++ allows,
    // where a pointer of the other type would break strict aliasing
    if (compilation->is_intrinsic(module, name)) {
        bool to_bits = name == "bits_of";

        needs_memcpy = true;

        return std::string(to_bits ? "uint64_t" : "double")
             + " bits; std::memcpy(&bits, &"
             + name_at_param(module_index, params[0])
             + ", sizeof(bits)); return bits;";
    }

    if (module->get_name() != "std.low_io") {
        return "";
    }
    std::string handle = params.size() > 0
                             ? "(FILE*) " + name_at_param(module_index, params[0])
                             : "";

    // a path and a character are the second thing each of the two takes, and
    // the handle is always the first
    if (name == "__io_open_read" || name == "__io_open_write") {
        return "return (int8_t*) fopen(" + name_at_param(module_index, params[0])
             + ", \"" + (name == "__io_open_read" ? "r" : "w") + "\");";
    }

    // fgetc gives back an int and -1 for the end; the char is what Haard
    // asked for and 'feof' below is the other half of the answer
    if (name == "__io_read") {
        return "return (char) fgetc(" + handle + ");";
    }

    if (name == "__io_at_end") {
        return "return feof(" + handle + ") != 0;";
    }

    if (name == "__io_write") {
        return "fputc(" + name_at_param(module_index, params[1]) + ", "
             + handle + ");";
    }

    if (name == "__io_close") {
        return "fclose(" + handle + ");";
    }

    if (name == "__io_flush") {
        return "fflush(" + handle + ");";
    }

    if (name == "__io_stdout") {
        return "return (int8_t*) stdout;";
    }

    if (name == "__io_stdin") {
        return "return (int8_t*) stdin;";
    }

    if (name == "__io_stderr") {
        return "return (int8_t*) stderr;";
    }

    // the one way a program stops on its own, Hadley 2026-10-07: what was
    // printed goes out first, since abort() flushes nothing
    // Record 0083, answer 9: what a container's own 'operator[]' asks
    if (name == "__check_index") {
        needs_index = true;
        return "__index(" + name_at_param(module_index, params[0]) + ", "
             + name_at_param(module_index, params[1]) + ");";
    }

    if (name == "__abort") {
        needs_abort = true;
        return "fflush(stdout); fflush(stderr); abort();";
    }

    // the file system, Hadley 2026-12-18: POSIX's, which asks the kernel what
    // the native runtime asks it, so the three paths answer alike
    if (name.compare(0, 5, "__fs_") == 0) {
        needs_file_system = true;
    }

    if (name == "__fs_stat") {
        std::string path = name_at_param(module_index, params[0]);
        std::string size = name_at_param(module_index, params[1]);

        return "struct stat found; if (stat(" + path + ", &found) != 0) { *"
             + size + " = 0; return 0; } bool file = S_ISREG(found.st_mode); *"
             + size + " = file ? (uint64_t) found.st_size : 0; return file ? 1"
             + " : S_ISDIR(found.st_mode) ? 2 : 3;";
    }

    if (name == "__fs_open_directory") {
        return "return (int8_t*) opendir(" + name_at_param(module_index, params[0])
             + ");";
    }

    // '.' and '..' are never given
    if (name == "__fs_next_entry") {
        return "struct dirent* entry; while ((entry = readdir((DIR*) "
             + name_at_param(module_index, params[0])
             + ")) != nullptr) { char* name = entry->d_name; if (name[0] == '.'"
               " && (name[1] == '\\0' || (name[1] == '.' && name[2] == '\\0')))"
               " { continue; } return name; } return nullptr;";
    }

    if (name == "__fs_close_directory") {
        return "closedir((DIR*) " + name_at_param(module_index, params[0]) + ");";
    }

    if (name == "__fs_current_directory") {
        return "return getcwd(" + name_at_param(module_index, params[0]) + ", "
             + name_at_param(module_index, params[1]) + ") != nullptr;";
    }

    return "";
}

std::string Emitter::support_function(const std::string& name) {
    u32 support = compilation->get_support_module();
    Module* module = compilation->get_module(support);
    AstQuery query;

    query.set_module(module);

    for (u32 function : query.get_functions()) {
        if (query.get_declaration_name(function) == name) {
            return name_of(support,
                           module->get_symbols()->candidate_of(function));
        }
    }

    fail("the support package has no '" + name + "'");
    return "";
}

// the C++ name of a parameter, which is the one thing a written body has to
// agree with the emitted signature about
std::string Emitter::name_at_param(u32 module_index, u32 parameter) {
    Module* module = compilation->get_module(module_index);
    u32 candidate = module->get_symbols()->candidate_of(parameter);

    return candidate == 0 ? "" : name_of(module_index, candidate);
}

// The method a class declares under this name, its own and not a base's. The
// emitter asks a class for a name in exactly one place -- record 0051's
// argument list -- and it asks the way record 0040's 'for ... in' asks for
// 'iterator': by name, so no library class is known here by its type
u32 Emitter::method_named(u32 module_index, u32 declaration,
                          const std::string& wanted) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    u32 body = table->scope_owned_by(
        table->get_candidate(declaration)->ast_node);
    u32 interned = module->get_strings()->find(hash_name(wanted), wanted);

    if (body == 0 || interned == INVALID_STRING) {
        return 0;
    }

    u32 symbol = table->find(body, interned);

    return symbol == 0 ? 0 : table->get_symbol(symbol)->candidates;
}

// Haard's entry point is a 'def main' of the entry module, which is module 0.
// C++ wants its own signature, so the shim is the one function here that no
// Haard source wrote.
//
// Record 0051: there are three of them, told apart by what 'main' takes.
// Nothing is overloaded here -- the program declares one 'main' and this picks
// the shim that fits it
void Emitter::emit_main() {
    Module* module = compilation->get_module(0);
    AstQuery query;

    query.set_module(module);

    for (u32 function : query.get_functions()) {
        if (query.get_declaration_name(function) != "main") {
            continue;
        }

        u32 candidate = module->get_symbols()->candidate_of(function);

        if (candidate == 0) {
            continue;
        }

        u32 count = (u32) query.get_params(function).size();

        if (count == 0) {
            out << "int main() {\n    return " << name_of(0, candidate)
                << "();\n}\n";

            return;
        }

        if (count == 2 && emit_main_with_argv(candidate)) {
            return;
        }

        if (count == 1 && emit_main_with_a_list(candidate)) {
            return;
        }
    }

    fail("the entry module declares no 'main' that takes nothing, an "
         "(i32, char**), or one list of arguments");
}

// 'def main : i32 / @argc : i32 / @argv : char**' -- C's own pair, handed
// straight through. Nothing is built and nothing is freed
bool Emitter::emit_main_with_argv(u32 candidate) {
    Module* module = compilation->get_module(0);
    std::vector<u32> written =
        module->get_types()->get_arguments(
            module->get_symbols()->get_candidate(candidate)->type);
    TypeTable* types = module->get_types();

    if (written.size() != 3) {
        return false;
    }

    Type* first = types->get_type(written[0]);
    Type* second = types->get_type(written[1]);

    if (first->kind != TYPE_BUILTIN
        || !is_a_whole_number((BuiltinType) first->subject)
        || second->kind != TYPE_POINTER) {
        return false;
    }

    Type* once = types->get_type(types->get_argument(second->first_argument));

    if (once->kind != TYPE_POINTER
        || types->get_type(types->get_argument(once->first_argument))->subject
               != BUILTIN_CHAR) {
        return false;
    }

    out << "int main(int argc, char **argv) {\n    return "
        << name_of(0, candidate) << "(("
        << type_name(0, written[0]) << ") argc, argv);\n}\n";

    return true;
}

// 'def main : i32 / @args : String[]' -- one list, built here out of argc and
// argv. The class is asked for 'add' **by name**, the way record 0040 asks a
// container for 'iterator', so nothing about 'Array' or 'String' is known in
// this file: what the list holds is whatever 'add' takes, and it is built from
// the 'char*' by record 0045's construction
bool Emitter::emit_main_with_a_list(u32 candidate) {
    Module* module = compilation->get_module(0);
    TypeTable* types = module->get_types();
    std::vector<u32> written = types->get_arguments(
        module->get_symbols()->get_candidate(candidate)->type);

    if (written.size() != 2) {
        return false;
    }

    Type* holder = types->get_type(types->value_of(written[0]));

    if (holder->kind != TYPE_NAMED) {
        return false;
    }

    u32 adder = method_named(holder->module, holder->subject, "add");

    if (adder == 0) {
        fail(type_name(0, written[0]) + " declares no 'add', so 'main' cannot "
             "be given its arguments as one of them");
        return true;
    }

    Module* owner = compilation->get_module(holder->module);
    std::vector<u32> takes = owner->get_types()->get_arguments(
        owner->get_symbols()->get_candidate(adder)->type);

    if (takes.size() != 2) {
        fail("'add' takes one argument where 'main' needs it to take the "
             "text of one");
        return true;
    }

    Type* element = owner->get_types()->get_type(
        owner->get_types()->value_of(takes[0]));

    if (element->kind != TYPE_NAMED) {
        fail("'add' does not take a class, so 'main' has nothing to build an "
             "argument out of");
        return true;
    }

    // Record 0031, asked here because the shim is the one call in the program
    // that no Haard source wrote -- so nothing else was going to ask it. A
    // class that owns something and has not said how it is copied cannot be
    // handed over by value, and handing it over anyway is a double free that
    // g++ writes without a word
    u32 declaration = owner->get_symbols()->get_candidate(holder->subject)
                          ->ast_node;

    if (types->get_type(written[0])->kind != TYPE_REFERENCE
        && member_named(holder->module, declaration, "destroy") != 0
        && copy_init_of(holder->module, declaration) == 0) {
        fail(type_name(0, written[0]) + " owns something and says nothing "
             "about being copied, so 'main' cannot take it by value");
        return true;
    }

    std::string list = name_of(holder->module, holder->subject);
    std::string one = name_of(element->module, element->subject);

    out << "int main(int argc, char **argv) {\n"
        << "    " << list << " args;\n\n"
        << "    for (int i = 0; i < argc; i++) {\n"
        << "        args." << name_of(holder->module, adder)
        << "(" << one << "(argv[i]));\n"
        << "    }\n\n"
        << "    return " << name_of(0, candidate) << "(args);\n}\n";

    return true;
}

void Emitter::emit_block(u32 module, u32 node) {
    if (node == 0) {
        return;
    }

    for (u32 child = child_of(module, node, 0); child != 0;
         child = compilation->get_module(module)->get_ast()
                     ->get_node(child)->get_sibling()) {
        emit_statement(module, child);
    }
}

void Emitter::emit_statement(u32 module, u32 node) {
    switch (kind_of(module, node)) {
    // 'pass' says the block is empty, and an empty block in C++ is written by
    // writing nothing
    case AST_PASS:
        return;

    // A block written as a statement of another block, which nothing in the
    // grammar builds: record 0040's foreach becomes one, holding the cursor
    // and the loop it walks with. It gets its braces, and they are not
    // decoration -- the loop variable and the cursor live in it, so two
    // foreach loops in one function declare two 'x'es that C++ never sees at
    // once
    case AST_BLOCK:
        line("{");
        indentation++;
        emit_block(module, node);
        indentation--;
        line("}");
        return;

    case AST_IF:
        emit_if(module, node);
        return;

    case AST_WHILE:
        emit_while(module, node);
        return;

    case AST_SWITCH:
        emit_switch(module, node);
        return;

    case AST_FOR:
        emit_for(module, node);
        return;

    case AST_LET_DECLARATION:
    case AST_CONST_DECLARATION:
        emit_binding(module, node);
        return;

    // 'a = 1' with no 'a' in sight declares one by being written, and in C++
    // that is a different line from an assignment to something that exists
    case AST_ASSIGNMENT:
        if (compilation->get_module(module)->get_symbols()
                ->candidate_of(node) != 0) {
            out << std::string(indentation * 4, ' ');
            emit_declaring_assignment(module, node);
            out << ";\n";
            return;
        }

        break;

    case AST_RETURN: {
        u32 value = child_of(module, node, 0);

        out << std::string(indentation * 4, ' ') << "return";

        if (value != 0) {
            out << " ";

            // record 0037: 'return "made"' from a function giving back a
            // String is a construction, and until 2026-09-08 it was the one
            // place the emitted C++ leaned on C++'s own conversion -- a
            // 'char*' returned where a class was promised, with nothing
            // written at all
            //
            // and 'return &&x' from a function giving back a class is that
            // class's move 'init', written out (Hadley, 2026-09-30)
            if (!emit_construction(module, value)
                && !emit_moved(module, module, returning, value)) {
                emit_expression(module, value);
            }
        }

        out << ";\n";
        return;
    }

    case AST_BREAK:
        line("break;");
        return;

    case AST_CONTINUE:
        line("continue;");
        return;

    default:
        break;
    }

    // anything else on a line of its own is an expression written for what it
    // does, which is most of the calls a program makes
    out << std::string(indentation * 4, ' ');
    emit_expression(module, node);
    out << ";\n";
}

// 'elif' is 'else if' and that is the whole of the desugaring: the tree keeps
// the three kinds apart because the source spells them apart, and C++ has one
void Emitter::emit_if(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    u32 condition = child_of(module_index, node, 0);
    u32 block = child_of(module_index, node, 1);
    u32 next = block == 0
                   ? 0
                   : module->get_ast()->get_node(block)->get_sibling();

    out << std::string(indentation * 4, ' ') << "if (";
    emit_expression(module_index, condition);
    out << ") {\n";
    indentation++;
    emit_block(module_index, block);
    indentation--;
    line("}");

    while (next != 0) {
        AstNodeKind kind = kind_of(module_index, next);

        if (kind == AST_ELIF) {
            u32 inner = child_of(module_index, next, 0);

            out << std::string(indentation * 4, ' ') << "else if (";
            emit_expression(module_index, inner);
            out << ") {\n";
            indentation++;
            emit_block(module_index, child_of(module_index, next, 1));
            indentation--;
            line("}");
        } else if (kind == AST_ELSE) {
            line("else {");
            indentation++;
            emit_block(module_index, child_of(module_index, next, 0));
            indentation--;
            line("}");
        }

        next = module->get_ast()->get_node(next)->get_sibling();
    }
}

// Haard's switch has **no fall through**, so every block ends in a 'break'
// this emitter writes; and cases are grouped by writing one with no block,
// which is C++'s fall through used on purpose -- two labels in a row and one
// body under them.
//
// The braces are not decoration: a case body declares locals, and C++ refuses
// a declaration that a later label can jump over
void Emitter::emit_switch(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    u32 subject = child_of(module_index, node, 0);

    u32 holder = module_index;
    u32 owner = enum_of_type(module_index, subject, holder);
    bool tagged = owner != 0 && carries_a_payload(holder, owner);
    bool captures = tagged && captures_anything(module_index, node);
    std::string held;

    // A switch that takes a payload apart reads its subject **twice** -- once
    // for the tag and once per name it binds -- so it is bound to a name
    // first. Without it 'switch f():' would call f once per capture
    if (captures) {
        held = "__sw" + std::to_string(constant_count++);

        line("{");
        indentation++;

        // a **reference** when the subject has a name to refer to, so that
        // what the cases bind is the value being switched over and not a copy
        // of it -- and a copy when it does not, since a temporary has to
        // outlive the switch
        u32 whole = type_at(module_index, subject);

        if (!is_an_rvalue(module_index, subject)) {
            whole = module->get_types()->reference(
                module->get_types()->value_of(whole));
        }

        out << std::string(indentation * 4, ' ')
            << declare(module_index, whole, held) << " = ";
        emit_expression(module_index, subject);
        out << ";\n";
    }

    out << std::string(indentation * 4, ' ') << "switch (";

    // wrapped when a '.' follows it: 'switch *this' over a tagged union was
    // '*this.tag', which C++ reads as '*(this.tag)'
    if (captures) {
        out << held;
    } else if (tagged) {
        emit_operand(module_index, subject, 2);
    } else {
        emit_expression(module_index, subject);
    }

    // a tagged union is switched over by its **tag**, and a plain enum is the
    // value itself
    out << (tagged ? ".tag" : "") << ") {\n";

    indentation++;

    std::vector<u32> group;

    for (u32 child = module->get_ast()->get_node(subject)->get_sibling();
         child != 0;
         child = module->get_ast()->get_node(child)->get_sibling()) {
        u32 block = 0;

        if (kind_of(module_index, child) == AST_DEFAULT) {
            line("default:");
            block = child_of(module_index, child, 0);
        } else {
            u32 pattern = child_of(module_index, child, 0);

            out << std::string(indentation * 4, ' ') << "case ";

            // over an integer or a char the pattern is the value itself, and
            // over an enum it is a variant that has to be found in it
            if (is_a_value_switch(module_index, subject)) {
                emit_expression(module_index, pattern);
            } else if (tagged) {
                out << tag_of(holder, owner,
                              variant_of(holder, owner, module_index,
                                         name_of_pattern(module_index,
                                                         pattern)));
            } else {
                out << label_of(module_index, subject, pattern);
            }

            out << ":\n";

            group.push_back(child);
            block = module->get_ast()->get_node(pattern)->get_sibling();
        }

        // a case with no block runs the one below it, which is what the two
        // labels in a row already say
        if (block == 0) {
            continue;
        }

        line("{");
        indentation++;

        // and what the group captures is bound at the top of the body it
        // shares, one declaration per name
        emit_captures(module_index, group, held, holder, owner);

        emit_block(module_index, block);
        line("break;");
        indentation--;
        line("}");

        group.clear();
    }

    indentation--;
    line("}");

    if (captures) {
        indentation--;
        line("}");
    }
}

// whether any case of this switch takes its variant apart, which is what
// makes the subject worth binding to a name
bool Emitter::captures_anything(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    for (u32 child = child_of(module_index, node, 0); child != 0;
         child = module->get_ast()->get_node(child)->get_sibling()) {
        if (kind_of(module_index, child) == AST_CASE
            && query.get_captures(child).size() > 0) {
            return true;
        }
    }

    return false;
}

// What a group of cases binds, at the top of the body they share. Every case
// in the group binds the same names for the same types -- Hadley's rule --
// so what differs between them is only which member of the union the value
// comes out of, and that is a question about the tag
void Emitter::emit_captures(u32 module_index, const std::vector<u32>& group,
                            const std::string& held, u32 holder, u32 owner) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    AstQuery query;

    if (group.size() == 0 || held.size() == 0) {
        return;
    }

    query.set_module(module);

    std::vector<u32> captures = query.get_captures(group.back());
    u32 scope = table->scope_owned_by(group.back());

    for (u32 i = 0; i < captures.size(); i++) {
        u32 candidate = capture_of(module_index, scope, captures[i]);

        if (candidate == 0) {
            fail("a case that binds a name nothing declared");
            return;
        }

        out << std::string(indentation * 4, ' ')
            << declare(module_index, table->get_candidate(candidate)->type,
                       name_of(module_index, candidate))
            << " = ";

        // one case in the group is the ordinary shape; several are a question
        // about the tag, since the value comes out of a different member of
        // the union in each
        for (u32 at = 0; at + 1 < group.size(); at++) {
            out << held << ".tag == "
                << tag_of(holder, owner,
                          variant_of(holder, owner, module_index,
                                     name_of_pattern(module_index,
                                                     child_of(module_index,
                                                              group[at], 0))))
                << " ? " << held << "."
                << member_of_variant(module_index, holder, owner, group[at])
                << "._" << i << " : ";
        }

        out << held << "."
            << member_of_variant(module_index, holder, owner, group.back())
            << "._" << i << ";\n";
    }
}

// the C++ name of the union member a case's variant holds its payload in
std::string Emitter::member_of_variant(u32 module_index, u32 holder, u32 owner,
                                       u32 one_case) {
    u32 member = variant_of(holder, owner, module_index,
                            name_of_pattern(module_index,
                                            child_of(module_index, one_case,
                                                     0)));
    u32 candidate = member == 0
                        ? 0
                        : compilation->get_module(holder)->get_symbols()
                              ->candidate_of(member);

    return candidate == 0 ? "0" : name_of(holder, candidate);
}

// the candidate a capture's name was declared as, found by name in the scope
// its case owns -- every capture of one case points at the same switch, so
// the node is not what tells them apart
u32 Emitter::capture_of(u32 module_index, u32 scope, u32 name) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    std::string wanted = text_of(module_index, name);

    if (scope == 0) {
        return 0;
    }

    for (u32 symbol = table->get_scope(scope)->symbols; symbol != 0;
         symbol = table->get_symbol(symbol)->sibling_or_next) {
        if (std::string(module->get_strings()->get_text(
                table->get_symbol(symbol)->name)) != wanted) {
            continue;
        }

        return table->get_symbol(symbol)->candidates;
    }

    return 0;
}

// the enum declaration an expression's TYPE names -- the switch's subject is a
// value of one, and not the name of one
u32 Emitter::enum_of_type(u32 module_index, u32 node, u32& holder) {
    Module* module = compilation->get_module(module_index);
    TypeTable* types = module->get_types();
    u32 given = type_at(module_index, node);

    if (given == INVALID_TYPE) {
        return 0;
    }

    Type* entry = types->get_type(types->value_of(given));

    if (entry->kind != TYPE_NAMED) {
        return 0;
    }

    Module* owner = compilation->get_module(entry->module);

    if ((SymbolKind) owner->get_symbols()->get_candidate(entry->subject)->kind
        != SYMBOL_ENUM) {
        return 0;
    }

    holder = entry->module;

    return owner->get_symbols()->get_candidate(entry->subject)->ast_node;
}

// the identifier a pattern names: itself when bare, the right side when
// written 'Action.Idle', and the callee's when it captures
u32 Emitter::name_of_pattern(u32 module_index, u32 pattern) {
    Module* module = compilation->get_module(module_index);

    if (pattern == 0) {
        return 0;
    }

    if (kind_of(module_index, pattern) == AST_CALL) {
        return name_of_pattern(module_index, child_of(module_index, pattern, 0));
    }

    if (kind_of(module_index, pattern) == AST_DOT) {
        return module->get_ast()->get_node(child_of(module_index, pattern, 0))
            ->get_sibling();
    }

    return pattern;
}

// 'a.__equals(b)', when both sides are an enum whose variants carry
// something. A plain 'enum class' is compared by C++ itself, and everything
// else falls through to the operator it was written with
bool Emitter::emit_union_comparison(u32 module_index, u32 node, bool negated) {
    u32 left = child_of(module_index, node, 0);

    // Record 0067: two tuples compare element by element, down to what is
    // not a tuple. Each side is read once, by the lambda's parameters, and
    // the two may be different shapes of the same values -- a tuple of
    // references and a tuple of what they name
    if (is_a_tuple(module_index, left)) {
        u32 right = child_of(module_index, node, 1);
        std::vector<std::string> paths;

        equality_of(module_index, type_at(module_index, left), "l.", "r.",
                    paths);

        out << (negated ? "!" : "") << "[&](const "
            << declare(module_index,
                       compilation->get_module(module_index)->get_types()
                           ->value_of(type_at(module_index, left)), "")
            << "& l, const "
            << declare(module_index,
                       compilation->get_module(module_index)->get_types()
                           ->value_of(type_at(module_index, right)), "")
            << "& r) {\n";
        indentation++;
        out << std::string(indentation * 4 + 4, ' ') << "return ";

        for (u32 i = 0; i < paths.size(); i++) {
            out << (i > 0 ? "\n" + std::string(indentation * 4 + 8, ' ')
                              + "&& "
                          : "")
                << paths[i];
        }

        out << ";\n" << std::string(indentation * 4, ' ') << "}(";
        indentation--;
        emit_expression(module_index, left);
        out << ", ";
        emit_expression(module_index, right);
        out << ")";

        return true;
    }

    u32 holder = module_index;
    u32 owner = enum_of_type(module_index, left, holder);

    if (owner == 0 || !carries_a_payload(holder, owner)) {
        return false;
    }

    std::string why;

    // the enum is compared here, so here is where a payload with no
    // 'operator==' is worth reporting -- the declaration itself was fine
    if (!union_compares(holder, owner, why)) {
        fail(why);

        return true;
    }

    out << (negated ? "!" : "");
    emit_operand(module_index, left, 2);
    out << ".__equals(";
    emit_expression(module_index, child_of(module_index, node, 1));
    out << ")";

    return true;
}

// whether this switch is over a value rather than over an enum: an integer or
// a char, whose patterns are written values and need nothing looked up
bool Emitter::is_a_value_switch(u32 module_index, u32 subject) {
    Module* module = compilation->get_module(module_index);
    TypeTable* types = module->get_types();
    u32 given = type_at(module_index, subject);

    if (given == INVALID_TYPE) {
        return false;
    }

    return types->get_type(types->value_of(given))->kind == TYPE_BUILTIN;
}

// 'Enum::variant', which is the only spelling C++ has for a scoped enumerator.
// The variant is found in the enum the SUBJECT is of, which is what makes the
// bare 'case Up:' writable in the first place
std::string Emitter::label_of(u32 module_index, u32 subject, u32 pattern) {
    Module* module = compilation->get_module(module_index);
    TypeTable* types = module->get_types();
    u32 given = type_at(module_index, subject);

    if (given == INVALID_TYPE || pattern == 0) {
        fail("a case with no pattern");
        return "0";
    }

    Type* entry = types->get_type(types->value_of(given));

    if (entry->kind != TYPE_NAMED) {
        fail("a switch over something that is not an enum");
        return "0";
    }

    u32 named = pattern;

    if (kind_of(module_index, pattern) == AST_DOT) {
        named = module->get_ast()->get_node(child_of(module_index, pattern, 0))
                    ->get_sibling();
    }

    Module* holder = compilation->get_module(entry->module);
    SymbolTable* table = holder->get_symbols();
    AstQuery theirs;
    std::string wanted = text_of(module_index, named);

    theirs.set_module(holder);

    for (u32 member : theirs.get_variants(
             table->get_candidate(entry->subject)->ast_node)) {
        if (theirs.get_declaration_name(member) != wanted) {
            continue;
        }

        u32 candidate = table->candidate_of(member);

        if (candidate == 0) {
            break;
        }

        return name_of(entry->module, entry->subject) + "::"
             + name_of(entry->module, candidate);
    }

    fail("a case that names no variant");

    return "0";
}

void Emitter::emit_while(u32 module, u32 node) {
    out << std::string(indentation * 4, ' ') << "while (";
    emit_expression(module, child_of(module, node, 0));
    out << ") {\n";
    indentation++;
    emit_block(module, child_of(module, node, 1));
    indentation--;
    line("}");
}

// The three parts are always there as nodes even when the source wrote none of
// them -- 'for ; ; :' is a loop that runs forever -- so the two semicolons are
// written unconditionally and each part fills in what it has
void Emitter::emit_for(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    AstNodeKind parts[] = { AST_FOR_HEAD, AST_FOR_CONDITION,
                            AST_FOR_INCREMENT };
    u32 block = 0;

    out << std::string(indentation * 4, ' ') << "for (";

    for (u32 which = 0; which < 3; which++) {
        out << (which > 0 ? "; " : "");

        for (u32 part = child_of(module_index, node, 0); part != 0;
             part = module->get_ast()->get_node(part)->get_sibling()) {
            if (kind_of(module_index, part) != parts[which]) {
                continue;
            }

            emit_for_part(module_index, part);
            break;
        }
    }

    for (u32 part = child_of(module_index, node, 0); part != 0;
         part = module->get_ast()->get_node(part)->get_sibling()) {
        if (kind_of(module_index, part) == AST_BLOCK) {
            block = part;
        }
    }

    out << ") {\n";
    indentation++;
    emit_block(module_index, block);
    indentation--;
    line("}");
}

// one part, which holds a list: 'for i = 0, j = n' is two of them
void Emitter::emit_for_part(u32 module_index, u32 part) {
    Module* module = compilation->get_module(module_index);
    u32 written = 0;

    for (u32 inside = child_of(module_index, part, 0); inside != 0;
         inside = module->get_ast()->get_node(inside)->get_sibling()) {
        out << (written > 0 ? ", " : "");

        if (kind_of(module_index, inside) == AST_ASSIGNMENT
            && module->get_symbols()->candidate_of(inside) != 0) {
            // C++ writes one type for a whole declaration list, so a head
            // declaring two things of two types has no shape here. One is the
            // loop everybody writes
            if (written > 0) {
                fail("a 'for' head that declares more than one variable "
                     "cannot be emitted yet");
                return;
            }

            emit_declaring_assignment(module_index, inside);
        } else {
            emit_expression(module_index, inside);
        }

        written++;
    }
}

void Emitter::emit_binding(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    // 'let a, b = 1, 2' is several bindings under one statement
    for (u32 binding = child_of(module_index, node, 0); binding != 0;
         binding = module->get_ast()->get_node(binding)->get_sibling()) {
        u32 candidate = module->get_symbols()->candidate_of(binding);

        if (candidate == 0) {
            fail("a binding that declares nothing");
            return;
        }

        u32 expression = query.get_binding_expression(binding);
        u32 type = module->get_symbols()->get_candidate(candidate)->type;

        // said here rather than left to 'declare', which would only be able to
        // say that some type was never built. A binding with no type is a kind
        // the typer has no answer for yet -- a hash literal, a range, a symbol
        // -- and naming the binding is what points at the line
        if (type == INVALID_TYPE) {
            fail("'" + query.get_declaration_name(binding)
                 + "' has no type the emitter can write");
            return;
        }

        hoist_temporaries(module_index, expression);

        // record 0021's dynamic array, which is a construction and not an
        // assignment: it needs two lines and the second one names the first.
        //
        // A braced one joins it only when it CONSTRUCTS something -- on its
        // own it is a C++ array and an ordinary initialiser
        bool constructs =
            expression != 0
            && kind_of(module_index, expression) == AST_ARRAY
            && module->get_resolutions()->get(expression)->candidate != 0;

        // and record 0037's string literal is one too, which the branch below
        // writes as direct initialisation -- 'String s("abc")' and not
        // 'String s = "abc"', which would be C++ choosing the constructor
        bool built = is_a_construction(module_index, expression);

        if (expression != 0
            && (kind_of(module_index, expression) == AST_LIST || constructs)) {
            emit_array_literal(module_index, expression, type,
                               name_of(module_index, candidate));
            continue;
        }

        out << std::string(indentation * 4, ' ')
            << declare(module_index, type, name_of(module_index, candidate));

        // 'let b = &&a': the move 'init', by its tag. Without one it is the
        // copy, which the plain initialiser below already is
        if (expression != 0
            && kind_of(module_index, expression) == AST_MOVE) {
            out << " = ";

            if (!emit_moved(module_index, module_index, type, expression)) {
                emit_expression(module_index, expression);
            }

            out << ";\n";
            continue;
        }

        // record 0023's conversion is a construction, so it is written as one
        // and not as an assignment C++ would have to work out
        if (built
            || (expression != 0
                && type_at(module_index, expression) != type
                && module->get_types()->get_type(type)->kind == TYPE_NAMED
                && type_at(module_index, expression) != INVALID_TYPE)) {
            out << "(";
            emit_expression(module_index, expression);
            out << ");\n";
            continue;
        }

        if (expression != 0) {
            out << " = ";
            emit_initialiser(module_index, expression);
        }

        out << ";\n";
    }
}

// An assignment that declared by being written. Its left side is not a use, so
// the ResolutionTable has nothing for it -- what it named is on the candidate
// the collector hung on the assignment itself
void Emitter::emit_declaring_assignment(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    u32 candidate = module->get_symbols()->candidate_of(node);
    u32 type = module->get_symbols()->get_candidate(candidate)->type;

    if (type == INVALID_TYPE) {
        fail("'" + text_of(module_index, child_of(module_index, node, 0))
             + "' has no type the emitter can write");
        return;
    }

    out << declare(module_index, type, name_of(module_index, candidate))
        << " = ";
    emit_expression(module_index, child_of(module_index, node, 1));
}

// The body of a string or a char literal as C++ reads it. Haard's escapes are
// C's with one more, and it is Hadley's, 2026-09-30: '\$' is a dollar sign, so
// "\${n}" is the text ${n} and no interpolation. C++ has no such escape --
// g++ took it as an unknown one and warned, which is how "\${" worked by
// accident before it was decided -- so it is written as the bare '$'.
//
// Everything else is passed through in pairs, which is also what keeps a
// trailing backslash from escaping the quote. And the one character that
// needs an escape it did not have is the quote C++ closes on: Haard writes a
// string between either quote, so 'say "hi"' holds a bare '"'
static std::string cpp_escapes(const std::string& body, char quote) {
    std::string result;

    for (size_t i = 0; i < body.size(); i++) {
        if (body[i] == '\\' && i + 1 < body.size()) {
            // Record 0082: two digits in Haard, as many as follow in C++, so
            // "\xC3a" would be one byte too large for it. Three octal digits
            // are where C++ stops on its own
            if (body[i + 1] == 'x' && i + 3 < body.size()) {
                int byte = std::stoi(body.substr(i + 2, 2), nullptr, 16);

                result += '\\';
                result += (char) ('0' + (byte >> 6));
                result += (char) ('0' + ((byte >> 3) & 7));
                result += (char) ('0' + (byte & 7));
                i += 3;
                continue;
            }

            if (body[i + 1] != '$') {
                result += body[i];
            }

            result += body[i + 1];
            i++;
            continue;
        }

        if (body[i] == quote) {
            result += '\\';
        }

        result += body[i];
    }

    return result;
}

void Emitter::emit_expression(u32 module, u32 node) {
    if (node == 0) {
        return;
    }

    // record 0068: a temporary a binding hoisted is read by its name
    auto held = hoisted.find(std::make_pair(module, node));

    if (held != hoisted.end()) {
        out << held->second;
        return;
    }

    switch (kind_of(module, node)) {
    // what C++ reads as the same number: no '_' between digits, and an
    // octal written with a bare '0' rather than '0o'. C++ took '1_000' as a
    // user-defined literal and refused it, after hdc had passed it
    case AST_INTEGER_LITERAL:
    case AST_FLOAT_LITERAL: {
        std::string text = text_of(module, node);
        std::string written;

        for (size_t i = 0; i < text.size(); i++) {
            if (text[i] == '_') {
                continue;
            }

            if (i == 1 && text[0] == '0' && (text[1] | 0x20) == 'o') {
                continue;
            }

            written += text[i];
        }

        // A decimal C++ cannot fit in an int is a long, never an unsigned int
        // -- a hexadecimal one may be -- so a u32 beside it was worked out in
        // 64 bits and did not wrap: 'x + 3000000000' was 5000000000. The
        // suffix gives it the type it has in Haard, and one past the largest
        // i64 needs it to be a C++ number at all
        if (kind_of(module, node) == AST_INTEGER_LITERAL && text[0] != '0') {
            u32 type = builtin_of(module, node);

            if (type == BUILTIN_U32 && std::stoull(written) > 0x7fffffff) {
                written += "u";
            } else if ((type == BUILTIN_U64 || type == BUILTIN_USIZE)
                       && std::stoull(written) > 0x7fffffffffffffff) {
                written += "ull";
            }
        }

        out << written;
        return;
    }

    // Haard writes a string with either quote and C++ wants the double one.
    // The bytes between them are the same escapes in both languages but one
    // -- see 'cpp_escapes'
    case AST_STRING_LITERAL: {
        std::string text = text_of(module, node);

        if (text.size() >= 2) {
            text = text.substr(1, text.size() - 2);
        }

        out << "\"" << cpp_escapes(text, '"') << "\"";
        return;
    }

    case AST_CHAR_LITERAL: {
        std::string text = text_of(module, node);

        if (text.size() >= 2) {
            text = text.substr(1, text.size() - 2);
        }

        out << "'" << cpp_escapes(text, '\'') << "'";
        return;
    }

    // Record 0041: the entry, and not the name. Two ':foo' anywhere in the
    // program are the same pointer, which is what makes comparing two
    // symbols a comparison of two addresses
    case AST_SYMBOL_LITERAL:
        out << "__symbols[" << symbol_entry(text_of(module, node)) << "]";
        return;

    case AST_TRUE:
        out << "true";
        return;

    case AST_FALSE:
        out << "false";
        return;

    case AST_NULL_LITERAL:
        out << "nullptr";
        return;

    // Record 0054. The type arguments were the type phase's business and are
    // gone by now: what this call means is the clone, and the clone's name is
    // written on the name node underneath
    case AST_GENERIC_NAME:
        emit_expression(module, child_of(module, node, 0));
        return;

    case AST_THIS:
        out << self;
        return;

    case AST_CLOSURE:
        emit_closure(module, node);
        return;

    case AST_IDENTIFIER:
        emit_identifier(module, node);
        return;

    // '::' carries no text of its own: one child is '::name' and two are
    // 'alias::name', and the name is the last of them either way. The alias
    // and the module name do not survive into the C++ and must not -- what
    // the name means is a declaration in some module, and the mangled name
    // already says which one
    case AST_SCOPE: {
        Ast* ast = compilation->get_module(module)->get_ast();
        u32 first = child_of(module, node, 0);
        u32 second = first == 0 ? 0 : ast->get_node(first)->get_sibling();
        u32 name = second == 0 ? first : second;
        std::string text = name == 0 ? "" : name_at(module, name);

        if (text.size() == 0) {
            fail("a qualified name that names no declaration");
            return;
        }

        out << text;
        return;
    }

    case AST_PARENTHESIS:
        out << "(";
        emit_expression(module, child_of(module, node, 0));
        out << ")";
        return;

    case AST_CALL:
        emit_call(module, node);
        return;

    // record 0018's third coercion: '.' reads a member of a value and of a
    // pointer alike, and C++ does not, so which one is written is a question
    // about the left side's type and not about what the source spelled
    case AST_DOT:
        emit_member(module, node, is_pointer(module, child_of(module, node, 0)));
        return;

    case AST_ARROW:
        emit_member(module, node, true);
        return;

    // record 0037's empty literal, which needs no fixed array and so was
    // never hoisted into a binding: one call, pointing at nothing
    case AST_LIST:
    case AST_ARRAY:
        if (child_of(module, node, 0) == 0) {
            out << declare(module, type_at(module, node), "") << "(nullptr, 0)";
            return;
        }

        break;

    case AST_INDEX:
        if (emit_operator(module, node)) {
            return;
        }

        // record 0067: a tuple's '[n]' is its field, and n is written
        if (is_a_tuple(module, child_of(module, node, 0))) {
            emit_operand(module, child_of(module, node, 0), 2);
            out << ".e" << position_of(module, child_of(module, node, 1));
            return;
        }

        emit_operand(module, child_of(module, node, 0), 2);
        out << "[";

        // answer 9: a fixed array knows its length, and a raw pointer is the
        // unchecked way out
        if (is_a_fixed_array(module, child_of(module, node, 0))) {
            needs_index = true;
            out << "__index(";
            emit_expression(module, child_of(module, node, 1));
            out << ", " << compilation->get_module(module)->get_types()
                               ->get_type(types_value(
                                   module, child_of(module, node, 0)))
                               ->subject
                << ")";
        } else {
            emit_expression(module, child_of(module, node, 1));
        }
        out << "]";
        return;

    // three answers, in order: the operator a class overloaded (record
    // 0034), record 0031's assignment, and C++'s own for everything else
    case AST_ASSIGNMENT:
        if (emit_operator(module, node) || emit_copy_assignment(module, node)) {
            return;
        }

        emit_binary(module, node, "=");
        return;
    case AST_PLUS_ASSIGNMENT: emit_wrapping_compound(module, node, "+="); return;
    case AST_MINUS_ASSIGNMENT: emit_wrapping_compound(module, node, "-="); return;
    case AST_TIMES_ASSIGNMENT: emit_wrapping_compound(module, node, "*="); return;
    case AST_DIVISION_ASSIGNMENT: emit_compound(module, node, "/"); return;
    case AST_MODULO_ASSIGNMENT: emit_compound(module, node, "%"); return;
    case AST_BITWISE_AND_ASSIGNMENT: emit_binary(module, node, "&="); return;
    case AST_BITWISE_OR_ASSIGNMENT: emit_binary(module, node, "|="); return;
    case AST_BITWISE_XOR_ASSIGNMENT: emit_binary(module, node, "^="); return;
    case AST_BITWISE_LEFT_SHIFT_ASSIGNMENT:
        emit_compound(module, node, "<<"); return;
    case AST_BITWISE_RIGHT_SHIFT_ASSIGNMENT:
        emit_compound(module, node, ">>"); return;
    case AST_INTEGER_DIVISION_ASSIGNMENT:
        emit_compound(module, node, "//"); return;
    case AST_BITWISE_UNSIGNED_RIGHT_SHIFT_ASSIGNMENT:
        emit_compound(module, node, ">>>"); return;

    case AST_PLUS: emit_wrapping(module, node, "+"); return;
    case AST_MINUS: emit_wrapping(module, node, "-"); return;
    case AST_TIMES: emit_wrapping(module, node, "*"); return;
    case AST_DIVISION: emit_division(module, node, "/"); return;
    case AST_MODULO: emit_division(module, node, "%"); return;

    // Record 0057's three: an operator Haard has and C++ has not. Each is a
    // call to a helper written above the program, or -- where C++'s own
    // operator already means the same thing -- that operator
    // Record 0057. What the container was asked is written on this node, and
    // the value is the argument -- so the two operands change places
    case AST_IN: emit_membership(module, node, false); return;
    case AST_NOT_IN: emit_membership(module, node, true); return;

    case AST_POWER: emit_power(module, node); return;
    case AST_INTEGER_DIVISION: emit_floor_division(module, node); return;

    case AST_BITWISE_UNSIGNED_RIGHT_SHIFT:
        emit_shift(module, node, ">>>");
        return;

    // both spellings of each, because the tree keeps them apart and C++ has
    // one of each
    case AST_LOGICAL_AND: emit_binary(module, node, "&&"); return;
    case AST_LOGICAL_OR: emit_binary(module, node, "||"); return;
    case AST_LOGICAL_NOT:
    case AST_LOGICAL_NOT_OPERATOR: emit_unary(module, node, "!"); return;

    // Two enums compare by being the same variant carrying the same things,
    // and a tagged union has no C++ '==' -- the struct carries a comparison
    // this emitter wrote, for the same reason it carries a destructor
    case AST_EQUAL:
        if (emit_union_comparison(module, node, false)) {
            return;
        }

        emit_binary(module, node, "==");
        return;

    case AST_NOT_EQUAL:
        if (emit_union_comparison(module, node, true)) {
            return;
        }

        emit_binary(module, node, "!=");
        return;
    case AST_LESS_THAN: emit_binary(module, node, "<"); return;
    case AST_GREATER_THAN: emit_binary(module, node, ">"); return;
    case AST_LESS_THAN_OR_EQUAL: emit_binary(module, node, "<="); return;
    case AST_GREATER_THAN_OR_EQUAL: emit_binary(module, node, ">="); return;

    case AST_BITWISE_AND: emit_binary(module, node, "&"); return;
    case AST_BITWISE_OR: emit_binary(module, node, "|"); return;
    case AST_BITWISE_XOR: emit_binary(module, node, "^"); return;
    case AST_BITWISE_LEFT_SHIFT: emit_shift(module, node, "<<"); return;
    case AST_BITWISE_RIGHT_SHIFT: emit_shift(module, node, ">>"); return;

    case AST_UNARY_MINUS: emit_sign(module, node, "-"); return;
    case AST_UNARY_PLUS: emit_unary(module, node, "+"); return;
    case AST_BITWISE_NOT: emit_sign(module, node, "~"); return;
    case AST_ADDRESS_OF: emit_unary(module, node, "&"); return;

    // '&&x' is what C++'s 'std::move(x)' is, written as the cast that one is
    // -- so it needs no '<utility>' and names no library. Whether a class's
    // move 'init' runs is decided where the value is BUILT, not here: see
    // 'is_move_init'
    case AST_MOVE:
        out << "static_cast<" << type_name(module, type_at(module, node))
            << ">(";
        emit_expression(module, child_of(module, node, 0));
        out << ")";
        return;
    case AST_DEREFERENCE: emit_unary(module, node, "*"); return;
    case AST_PRE_INCREMENT: emit_step(module, node, "++", false); return;
    case AST_PRE_DECREMENT: emit_step(module, node, "--", false); return;
    case AST_POST_INCREMENT: emit_step(module, node, "++", true); return;
    case AST_POST_DECREMENT: emit_step(module, node, "--", true); return;

    case AST_SIZEOF:
        out << "sizeof(" << type_name(module, type_at(module,
                                          child_of(module, node, 0))) << ")";
        return;

    case AST_CAST:
        if (emit_float_to_whole(module, node, child_of(module, node, 0))) {
            return;
        }

        out << "(" << type_name(module, type_at(module, node)) << ")(";
        emit_expression(module, child_of(module, node, 0));
        out << ")";
        return;

    // Record 0052: a range written as a value is a construction of the class
    // the typer built for it. 'stop' is one past the end, so the inclusive
    // spelling -- which is the one '..' is -- adds the step, and the
    // exclusive one is already there
    case AST_INCLUSIVE_RANGE:
    case AST_EXCLUSIVE_RANGE: {
        u32 made = type_at(module, node);
        Type* entry = compilation->get_module(module)->get_types()
                          ->get_type(made);

        if (entry->kind != TYPE_NAMED) {
            fail("a range whose type was never built");
            return;
        }

        out << name_of(entry->module, entry->subject) << "(";
        emit_expression(module, child_of(module, node, 0));
        out << ", ";

        if (kind_of(module, node) == AST_INCLUSIVE_RANGE) {
            const char* twin =
                wrapping_type(builtin_of(module, child_of(module, node, 1)));

            out << "(";

            if (twin != nullptr) {
                out << "(" << twin << ")";
            }

            out << "(";
            emit_expression(module, child_of(module, node, 1));
            out << ")) + 1";
        } else {
            emit_expression(module, child_of(module, node, 1));
        }

        out << ", 1)";
        return;
    }

    // record 0026: the arguments are the 'init' the type phase chose, and C++
    // reaches it the same way -- the constructor this emitter wrote for that
    // 'init' has the same parameters
    // the type node under a 'new' is a type and not an expression, so it is
    // not in the ResolutionTable at all. What is there is the 'new' itself,
    // which the typer answered with a pointer to what was made
    case AST_NEW: {
        u32 made = type_at(module, node);
        TypeTable* types = compilation->get_module(module)->get_types();
        Type* entry = types->get_type(made);

        if (made == INVALID_TYPE || entry->kind != TYPE_POINTER) {
            fail("a 'new' whose type was never built");
            return;
        }

        out << "new "
            << type_name(module, types->get_argument(entry->first_argument));

        // 'new T[n]' -- and the length is read off the TREE and not off the
        // type, because that is the only place it survives. A type is a value,
        // so a length that is not a literal cannot be one (TypeBuilder gives
        // it NO_LENGTH); the expression that wrote it is still a child of the
        // type node, and here it is an ordinary expression like any other.
        //
        // So a non-literal length works, and it works without agenda 5.3's
        // constant evaluation, which is about a length inside a **type**
        u32 written = child_of(module, node, 0);

        if (kind_of(module, written) == AST_ARRAY_TYPE) {
            u32 length = child_of(module, written, 1);

            out << "[";

            if (length != 0) {
                emit_expression(module, length);
            }

            out << "]";
            return;
        }

        // 'new T(...)' names its constructor on the 'new' itself
        {
            Resolution* built =
                compilation->get_module(module)->get_resolutions()->get(node);

            emit_call_arguments(module, second_child_of(module, node),
                                built->module, built->candidate);
        }
        return;
    }

    // Record 0067: the struct of its shape, built from a braced list. Each
    // element is built into what the shape holds, the way an argument is
    // built into its parameter
    case AST_TUPLE: {
        u32 type = type_at(module, node);
        std::vector<u32> elements =
            compilation->get_module(module)->get_types()->get_arguments(type);
        u32 at = 0;

        out << tuple_type_name(module, type) << "{";

        for (u32 child = child_of(module, node, 0); child != 0;
             child = compilation->get_module(module)
                         ->get_ast()
                         ->get_node(child)
                         ->get_sibling(),
                 at++) {
            out << (at > 0 ? ", " : "");
            emit_given(module, module,
                       at < elements.size() ? elements[at] : INVALID_TYPE,
                       child);
        }

        out << "}";
        return;
    }

    case AST_DELETE:
        out << "delete ";
        emit_operand(module, child_of(module, node, 0), 3);
        return;

    case AST_DELETE_ARRAY:
        out << "delete[] ";
        emit_operand(module, child_of(module, node, 0), 3);
        return;

    default:
        break;
    }

    fail("this expression cannot be emitted yet");
}

// C++'s own table, tighter first, with the two levels this emitter never
// writes -- the comma and the conditional -- left out. The numbers mean
// nothing on their own: only their order is read
int Emitter::precedence_of(u32 module, u32 node) {
    if (node == 0) {
        return 0;
    }

    // whatever it was written as, what comes out is 'left.method(right)', and
    // the postfix level is what a call is read at
    if (emitted_as_a_call(module, node)) {
        return 2;
    }

    switch (kind_of(module, node)) {
    // a literal, a name, and everything this emitter writes with its own
    // brackets around it -- a parenthesis kept from the source, a container
    // literal, a range, all of which come out as a call or a value
    case AST_INTEGER_LITERAL: case AST_FLOAT_LITERAL: case AST_CHAR_LITERAL:
    case AST_STRING_LITERAL: case AST_SYMBOL_LITERAL: case AST_TRUE:
    case AST_FALSE: case AST_NULL_LITERAL: case AST_THIS: case AST_IDENTIFIER:
    case AST_SCOPE: case AST_GENERIC_NAME: case AST_PARENTHESIS: case AST_LIST:
    case AST_ARRAY: case AST_HASH: case AST_INCLUSIVE_RANGE:
    case AST_EXCLUSIVE_RANGE: case AST_CLOSURE: case AST_TUPLE:
        return 1;

    case AST_CALL: case AST_INDEX: case AST_DOT: case AST_ARROW:
    case AST_POST_INCREMENT: case AST_POST_DECREMENT: case AST_SIZEOF:
    case AST_MOVE:
        return 2;

    case AST_UNARY_MINUS: case AST_UNARY_PLUS: case AST_BITWISE_NOT:
    case AST_LOGICAL_NOT: case AST_LOGICAL_NOT_OPERATOR: case AST_ADDRESS_OF:
    case AST_DEREFERENCE: case AST_PRE_INCREMENT: case AST_PRE_DECREMENT:
    case AST_CAST: case AST_NEW: case AST_DELETE: case AST_DELETE_ARRAY:
        return 3;

    // Record 0057. These three come out as a cast around a call --
    // '(int32_t) __power_i(a, b)' -- which C++ reads at the unary level,
    // except where the operand's type let them stay C++'s own operator
    // Record 0057: 'b.contains(a)', and the negated one wears a '!'
    case AST_IN:
        return 2;

    case AST_NOT_IN:
        return 3;

    case AST_POWER:
        return 3;

    case AST_INTEGER_DIVISION:
        return is_an_unsigned_whole_number(builtin_of(module, node)) ? 5 : 3;

    case AST_BITWISE_UNSIGNED_RIGHT_SHIFT:
        return is_an_unsigned_whole_number(builtin_of(module, node)) ? 7 : 3;

    // C++'s own compound operator over an unsigned, and a helper's call
    // otherwise
    case AST_INTEGER_DIVISION_ASSIGNMENT:
    case AST_BITWISE_UNSIGNED_RIGHT_SHIFT_ASSIGNMENT:
        return is_an_unsigned_whole_number(
                   builtin_of(module, child_of(module, node, 0))) ? 16 : 2;

    case AST_TIMES: case AST_DIVISION: case AST_MODULO: return 5;
    case AST_PLUS: case AST_MINUS: return 6;
    case AST_BITWISE_LEFT_SHIFT: case AST_BITWISE_RIGHT_SHIFT: return 7;

    case AST_LESS_THAN: case AST_GREATER_THAN:
    case AST_LESS_THAN_OR_EQUAL: case AST_GREATER_THAN_OR_EQUAL:
        return 9;

    case AST_EQUAL: case AST_NOT_EQUAL: return 10;
    case AST_BITWISE_AND: return 11;
    case AST_BITWISE_XOR: return 12;
    case AST_BITWISE_OR: return 13;
    case AST_LOGICAL_AND: return 14;
    case AST_LOGICAL_OR: return 15;

    case AST_ASSIGNMENT: case AST_PLUS_ASSIGNMENT: case AST_MINUS_ASSIGNMENT:
    case AST_TIMES_ASSIGNMENT: case AST_DIVISION_ASSIGNMENT:
    case AST_MODULO_ASSIGNMENT: case AST_BITWISE_AND_ASSIGNMENT:
    case AST_BITWISE_OR_ASSIGNMENT: case AST_BITWISE_XOR_ASSIGNMENT:
    case AST_BITWISE_LEFT_SHIFT_ASSIGNMENT:
    case AST_BITWISE_RIGHT_SHIFT_ASSIGNMENT:
        return 16;

    default:
        break;
    }

    // a kind this emitter has no C++ for. It reports that where it is written
    // and never reaches here with anything to wrap
    return 1;
}

bool Emitter::emitted_as_a_call(u32 module_index, u32 node) {
    AstNodeKind kind = kind_of(module_index, node);
    Module* module = compilation->get_module(module_index);

    // Record 0057's negated membership carries a candidate like the plain
    // one, and comes out as '!' in front of the call it chose -- which is a
    // unary expression and not a call
    if (kind == AST_NOT_IN) {
        return false;
    }

    // the typer writes a candidate down only for an operator a class
    // overloaded, so every builtin one answers no here
    if (module->get_resolutions()->get(node)->candidate != 0) {
        return true;
    }

    if (kind == AST_ASSIGNMENT) {
        return declares_copy(module_index,
                             type_at(module_index, child_of(module_index, node,
                                                            0)));
    }

    if ((kind == AST_EQUAL || kind == AST_NOT_EQUAL)
        && is_a_tuple(module_index, child_of(module_index, node, 0))) {
        return kind == AST_EQUAL;
    }


    if (kind == AST_EQUAL || kind == AST_NOT_EQUAL) {
        u32 holder = module_index;
        u32 owner = enum_of_type(module_index, child_of(module_index, node, 0),
                                 holder);

        // the negated one comes out as '!left.__equals(right)', which is a
        // unary expression and not a call
        return owner != 0 && carries_a_payload(holder, owner)
               && kind == AST_EQUAL;
    }

    return false;
}

void Emitter::emit_operand(u32 module, u32 node, int limit) {
    if (precedence_of(module, node) <= limit) {
        emit_expression(module, node);
        return;
    }

    out << "(";
    emit_expression(module, node);
    out << ")";
}

// Record 0025 writes C++ from the tree, and the tree is the only place the
// grouping still exists: the parser folded 'a + b & c' into 'a + (b & c)' by
// Haard's precedence and nothing downstream remembers that it was written
// without parentheses. Handing the operands straight to the output would let
// **C++'s** precedence regroup them -- '(a + b) & c', a different number,
// with no diagnostic anywhere -- so each side is asked what it would be read
// as over there, and wrapped when the answer is looser than this operator.
//
// Parentheses the source had are a node of their own and survive on their
// own; these are the ones the source did not need and C++ does
void Emitter::emit_binary(u32 module, u32 node, const std::string& oper) {
    if (emit_operator(module, node)) {
        return;
    }

    int level = precedence_of(module, node);

    // every binary operator C++ has is left associative except the
    // assignments, and the side that may hold an equal precedence unwrapped is
    // the one the folding starts from
    bool to_the_right = level == 16;

    emit_operand(module, child_of(module, node, 0),
                 to_the_right ? level - 1 : level);
    out << " " << oper << " ";
    emit_operand(module, child_of(module, node, 1),
                 to_the_right ? level : level - 1);
}

// Hadley 2026-10-20: a float going to a whole number it does not fit, or a NaN,
// stops the program, where a C++ cast is undefined. Written as the interpreter
// reads it: the two bounds of the type, as doubles
bool Emitter::emit_float_to_whole(u32 module, u32 node, u32 operand) {
    u32 from = builtin_of(module, operand);
    u32 to = builtin_of(module, node);

    if ((from != BUILTIN_F32 && from != BUILTIN_F64)
        || (to != BUILTIN_CHAR
            && (to == BUILTIN_COUNT || !is_a_whole_number((BuiltinType) to)))) {
        return false;
    }

    u32 width = bits_of((BuiltinType) to);
    bool sign = to != BUILTIN_CHAR && is_signed((BuiltinType) to);
    char low[64];
    char high[64];

    snprintf(low, sizeof low, "%.1f", sign ? -std::ldexp(1.0, width - 1) : 0.0);
    snprintf(high, sizeof high, "%.1f", std::ldexp(1.0, sign ? width - 1 : width));

    needs_float_fit = true;
    out << "(" << type_name(module, type_at(module, node)) << ")__float_fits(";
    emit_expression(module, operand);
    out << ", " << low << ", " << high << ")";

    return true;
}

// Record 0083, answer 1: '+', '-' and '*' on a whole number wrap, and a 'char'
// wraps at its eight bits (record 0081)
void Emitter::emit_wrapping(u32 module, u32 node, const std::string& oper) {
    if (emit_operator(module, node)) {
        return;
    }

    const char* twin = wrapping_type(builtin_of(module, node));

    // 'q - p' is an i64 and two pointers, and C++ counts it in elements
    if (twin == nullptr || is_pointer(module, child_of(module, node, 0))) {
        emit_binary(module, node, oper);
        return;
    }

    out << "(" << type_name(module, type_at(module, node)) << ")((" << twin
        << ")";
    emit_operand(module, child_of(module, node, 0), 3);
    out << " " << oper << " (" << twin << ")";
    emit_operand(module, child_of(module, node, 1), 3);
    out << ")";
}

// 'a += b'. The place is written once and in place, so 'xs[next()] += 1' calls
// 'next' once
void Emitter::emit_wrapping_compound(u32 module, u32 node,
                                     const std::string& oper) {
    if (emit_operator(module, node)) {
        return;
    }

    u32 which = builtin_of(module, child_of(module, node, 0));
    const char* twin = wrapping_type(which);

    if (twin == nullptr) {
        emit_binary(module, node, oper);
        return;
    }

    if (is_written_through_its_twin(which)) {
        out << "(" << twin << "&)";
    }

    emit_operand(module, child_of(module, node, 0), 3);
    out << " " << oper << " (" << twin << ")";
    emit_operand(module, child_of(module, node, 1), 3);
}

// '++x' and 'x++', whose value is read as the type it was
void Emitter::emit_step(u32 module, u32 node, const std::string& oper,
                        bool postfix) {
    u32 place = child_of(module, node, 0);
    u32 which = builtin_of(module, place);

    if (!is_written_through_its_twin(which)) {
        if (postfix) {
            emit_postfix(module, node, oper);
        } else {
            emit_unary(module, node, oper);
        }

        return;
    }

    out << "(" << type_name(module, types_value(module, place)) << ")";

    if (postfix) {
        out << "((" << wrapping_type(which) << "&)";
        emit_operand(module, place, 3);
        out << ")" << oper;
    } else {
        out << oper << "(" << wrapping_type(which) << "&)";
        emit_operand(module, place, 3);
    }
}

// '-x' wraps, so the lowest value is its own negative; a written '-5' is C++'s.
// '~x' over a narrow type is computed in an int and cut back to its width
void Emitter::emit_sign(u32 module, u32 node, const std::string& oper) {
    u32 operand = child_of(module, node, 0);
    u32 which = builtin_of(module, node);
    const char* twin = wrapping_type(which);

    if (oper == "-" && twin != nullptr
        && kind_of(module, operand) != AST_INTEGER_LITERAL) {
        out << "(" << type_name(module, type_at(module, node)) << ")(-(" << twin
            << ")";
        emit_operand(module, operand, 3);
        out << ")";
        return;
    }

    if (oper == "~" && twin != nullptr && bits_of((BuiltinType) which) < 32) {
        out << "(" << type_name(module, type_at(module, node)) << ")(";
        emit_unary(module, node, oper);
        out << ")";
        return;
    }

    emit_unary(module, node, oper);
}

// Record 0083, answer 3. A written divisor is not zero, the front end having
// refused it, and not -1, which is a sign and a literal; so it is C++'s own
// operator. Everything else asks a helper, which works in the widest of its
// family and is cast back: MIN / -1 of an i32 is 2147483648 there, and MIN again
void Emitter::emit_division(u32 module, u32 node, const std::string& oper) {
    if (emit_operator(module, node)) {
        return;
    }

    u32 which = builtin_of(module, node);
    bool whole = which == BUILTIN_CHAR
                 || (which != BUILTIN_COUNT
                     && is_a_whole_number((BuiltinType) which));

    if (!whole
        || kind_of(module, child_of(module, node, 1)) == AST_INTEGER_LITERAL) {
        emit_binary(module, node, oper);
        return;
    }

    out << "(" << type_name(module, type_at(module, node)) << ")"
        << arithmetic_helper(which, oper) << "(";
    emit_expression(module, child_of(module, node, 0));
    out << ", ";
    emit_expression(module, child_of(module, node, 1));
    out << ")";
}

// The helper of an operator over a whole number, marked as reached
std::string Emitter::arithmetic_helper(u32 which, const std::string& oper) {
    bool sign = which != BUILTIN_CHAR && is_signed((BuiltinType) which);
    std::string helper;

    if (oper == "/") {
        helper = sign ? "__div_i" : "__div_u";
    } else if (oper == "%") {
        helper = sign ? "__rem_i" : "__rem_u";
    } else if (oper == "//") {
        helper = sign ? "__floor_div_i" : "__div_u";
    } else if (oper == "<<") {
        helper = "__shl";
    } else if (oper == ">>") {
        helper = sign ? "__shr_i" : "__shr_u";
    } else {
        helper = "__shr_u";
    }

    reached_helpers.insert(helper);
    return helper;
}

// Record 0083, answer 2: a count at or past the width gives the arithmetic
// result, and a negative one counts as too large. A written count fits, the
// front end having refused the others, so it needs no test. '>>>' fills with
// zeroes where '>>' keeps the sign, which is Java's pair, so over a signed number
// it is a shift through the unsigned of the same width
void Emitter::emit_shift(u32 module, u32 node, const std::string& oper) {
    if (emit_operator(module, node)) {
        return;
    }

    u32 which = builtin_of(module, node);

    if (which == BUILTIN_COUNT || !is_a_whole_number((BuiltinType) which)) {
        if (oper == ">>>") {
            fail("'>>>' shifts a whole number, and this is not one");
            return;
        }

        emit_binary(module, node, oper);
        return;
    }

    std::string own = type_name(module, type_at(module, node));
    u32 left = child_of(module, node, 0);
    u32 right = child_of(module, node, 1);
    bool sign = is_signed((BuiltinType) which);

    if (kind_of(module, right) != AST_INTEGER_LITERAL) {
        out << "(" << own << ")" << arithmetic_helper(which, oper) << "(";

        if (oper == ">>>" && sign) {
            out << "(" << unsigned_twin(which) << ")";
            emit_operand(module, left, 3);
        } else {
            emit_expression(module, left);
        }

        out << ", ";
        emit_expression(module, right);
        out << ")";
        return;
    }

    const char* through = oper == "<<" ? wrapping_type(which)
                          : oper == ">>>" && sign ? unsigned_twin(which)
                                                  : nullptr;

    if (through == nullptr) {
        emit_binary(module, node, oper == ">>>" ? ">>" : oper);
        return;
    }

    out << "(" << own << ")((" << through << ")";
    emit_operand(module, left, 3);
    out << " " << (oper == ">>>" ? ">>" : oper) << " ";
    emit_operand(module, right, 6);
    out << ")";
}

void Emitter::emit_membership(u32 module_index, u32 node, bool negated) {
    Module* module = compilation->get_module(module_index);
    Resolution* found = module->get_resolutions()->get(node);

    if (found->candidate == 0) {
        fail("an 'in' whose 'contains' was never chosen");
        return;
    }

    u32 value = child_of(module_index, node, 0);
    u32 container = child_of(module_index, node, 1);

    if (negated) {
        out << "!";
    }

    emit_operand(module_index, container, 2);
    out << (is_pointer(module_index, container) ? "->" : ".")
        << name_of(found->module, found->candidate) << "(";

    // the same conversion an argument goes through, for the same reason
    // record 0034's operand goes through it: 'contains' is a method and this
    // is its argument
    u32 wanted = raw_parameter_of(found->module, found->candidate, 0);

    if (!emit_conversion(module_index, found->module, wanted, value)) {
        emit_expression(module_index, value);
    }

    out << ")";
}

u32 Emitter::builtin_of(u32 module_index, u32 node) {
    u32 type = type_at(module_index, node);

    if (type == INVALID_TYPE) {
        return BUILTIN_COUNT;
    }

    // a reference is the thing it names, so 'r += 1' asks about what 'r' names
    TypeTable* types = compilation->get_module(module_index)->get_types();
    Type* entry = types->get_type(types->value_of(type));

    if (entry->kind != TYPE_BUILTIN) {
        return BUILTIN_COUNT;
    }

    return entry->subject;
}

bool Emitter::is_a_fixed_array(u32 module_index, u32 node) {
    return type_at(module_index, node) != INVALID_TYPE
           && compilation->get_module(module_index)->get_types()
                      ->get_type(types_value(module_index, node))->kind
                  == TYPE_ARRAY;
}

u32 Emitter::types_value(u32 module_index, u32 node) {
    return compilation->get_module(module_index)->get_types()->value_of(
        type_at(module_index, node));
}

// 'a ** b'. C++ has no operator for it, so what comes out is a call, and the
// answer is cast back to the type the expression has -- the helpers work in
// the widest of each family so that three of them cover all thirteen builtins
void Emitter::emit_power(u32 module, u32 node) {
    if (emit_operator(module, node)) {
        return;
    }

    u32 which = builtin_of(module, node);
    const char* helper = nullptr;

    if (which == BUILTIN_F32 || which == BUILTIN_F64) {
        helper = "__power_f";
        needs_power_floating = true;
    } else if (which == BUILTIN_COUNT) {
        fail("a '**' whose type was never worked out");
        return;
    } else if (is_a_whole_number((BuiltinType) which)) {
        helper = is_signed((BuiltinType) which) ? "__power_i" : "__power_u";

        if (is_signed((BuiltinType) which)) {
            needs_power_signed = true;
        } else {
            needs_power_unsigned = true;
        }
    } else {
        fail("'**' raises a number, and this is " + type_name(module,
                                                     type_at(module, node)));
        return;
    }

    out << "(" << type_name(module, type_at(module, node)) << ")" << helper
        << "(";
    emit_expression(module, child_of(module, node, 0));
    out << ", ";
    emit_expression(module, child_of(module, node, 1));
    out << ")";
}

// 'a // b' floors and C++'s '/' truncates toward zero. The two differ exactly
// when the operands have different signs and the division is not exact, so an
// unsigned pair is C++'s own operator and nothing else is
void Emitter::emit_floor_division(u32 module, u32 node) {
    if (emit_operator(module, node)) {
        return;
    }

    u32 which = builtin_of(module, node);

    if (which == BUILTIN_COUNT) {
        fail("a '//' whose type was never worked out");
        return;
    }

    if (is_an_unsigned_whole_number(which)) {
        emit_division(module, node, "/");
        return;
    }

    const char* helper = nullptr;

    if (which == BUILTIN_F32 || which == BUILTIN_F64) {
        helper = "__floor_div_f";
        needs_floor_division_floating = true;
    } else if (is_a_whole_number((BuiltinType) which)) {
        helper = "__floor_div_i";
        reached_helpers.insert(helper);
    } else {
        fail("'//' divides a number, and this is " + type_name(module,
                                                      type_at(module, node)));
        return;
    }

    out << "(" << type_name(module, type_at(module, node)) << ")" << helper
        << "(";
    emit_expression(module, child_of(module, node, 0));
    out << ", ";
    emit_expression(module, child_of(module, node, 1));
    out << ")";
}

bool Emitter::emit_operator(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    Resolution* found = module->get_resolutions()->get(node);

    // the typer writes one down only for an operator a class overloaded, so
    // every builtin one falls straight through
    if (found->candidate == 0) {
        return false;
    }

    u32 left = child_of(module_index, node, 0);
    u32 holder = found->module;
    u32 candidate = found->candidate;

    // a string literal on the left is the class it builds (record 0037),
    // written in brackets since a method is called on it
    if (is_a_construction(module_index, left)) {
        out << "(";
        emit_construction(module_index, left);
        out << ")";
    } else {
        emit_operand(module_index, left, 2);
    }

    out << (is_pointer(module_index, left) ? "->" : ".")
        << name_of(holder, candidate) << "(";

    u32 right = child_of(module_index, node, 1);

    // An operator is a method (record 0034), so its operand is an argument
    // and goes through what an argument goes through: a right side of
    // another type is BUILT into the parameter's, and a value with no name is
    // given one to bind to.
    //
    // Without it 'text == "ready"' handed a 'char*' straight to an
    // 'operator==' taking a 'String&' -- which Haard accepted and **g++
    // refused**, the same failure the copy assignment had until 2026-09-08
    // and found the same way, by a program that had never been written
    if (right != 0) {
        u32 wanted = raw_parameter_of(holder, candidate, 0);

        emit_given(module_index, holder, wanted, right);
    }

    out << ")";

    return true;
}

// A prefix operator whose operand begins with the same character is **one
// token** to C++'s scanner: the '-' of '- -a' comes out as '--a', which is a
// pre-decrement of 'a' and not the double negation that was written, and '&'
// of '&x' is a '&&'. The parentheses are what keep them two
static bool glues_to(char oper, AstNodeKind operand) {
    if (oper != '-' && oper != '+' && oper != '&') {
        return false;
    }

    switch (operand) {
    case AST_UNARY_MINUS: case AST_PRE_DECREMENT: return oper == '-';
    case AST_UNARY_PLUS: case AST_PRE_INCREMENT: return oper == '+';
    case AST_ADDRESS_OF: return oper == '&';
    default: return false;
    }
}

void Emitter::emit_unary(u32 module, u32 node, const std::string& oper) {
    u32 operand = child_of(module, node, 0);

    out << oper;

    // a prefix operator takes another one unwrapped -- '!!x' is two nots --
    // unless the two would scan as a single token
    emit_operand(module, operand,
                 glues_to(oper[0], kind_of(module, operand)) ? 2 : 3);
}

void Emitter::emit_postfix(u32 module, u32 node, const std::string& oper) {
    emit_operand(module, child_of(module, node, 0), 2);
    out << oper;
}

void Emitter::emit_member(u32 module, u32 node, bool arrow) {
    u32 left = child_of(module, node, 0);

    // 'Colour.red' names a variant of a type and not a member of a value, and
    // it is the one '.' whose left side is a TYPE.
    //
    // Which C++ it becomes is the enum's shape: a scoped enumerator when
    // nothing carries a payload, and a call to the variant's **maker** when
    // something does. A variant that carries nothing is written with its
    // parentheses here, since nothing else will add them; one that carries
    // something is the callee of a call that adds its own
    if (!arrow && names_an_enum(module, left)) {
        u32 holder = module;
        u32 owner = enum_of(module, left, holder);
        u32 right = child_of(module, node, 1);

        // 'Option.Some(3)' names the generic on the left and means a clone:
        // the typer solved which, and wrote the clone's variant on the right
        Resolution* chosen =
            compilation->get_module(module)->get_resolutions()->get(right);

        if (chosen->candidate != 0) {
            Module* theirs = compilation->get_module(chosen->module);

            holder = chosen->module;
            owner = enum_of_variant(holder, chosen->candidate);
            emit_variant(holder, owner,
                         theirs->get_symbols()->get_candidate(
                             chosen->candidate)->ast_node,
                         false);
            return;
        }

        emit_variant(holder, owner, variant_of(holder, owner, module, right),
                     false);
        return;
    }

    u32 right = child_of(module, node, 1);
    Resolution* named = compilation->get_module(module)->get_resolutions()
                            ->get(right);
    u32 as_value = type_at(module, node);

    // Record 0074: 'super.value' is the member as the class that declares it
    // has it, named so in C++ -- 'this->Base::value' -- which is a call that
    // does not dispatch
    if (kind_of(module, left) == AST_SUPER) {
        // a field has no dispatch to skip, so it is the object's own
        if (named->candidate != 0
            && (SymbolKind) compilation->get_module(named->module)
                       ->get_symbols()->get_candidate(named->candidate)->kind
                   == SYMBOL_FIELD) {
            out << self << "->" << name_at(module, right);
            return;
        }

        u32 declared = named->candidate == 0
                           ? 0
                           : compilation->get_module(named->module)
                                 ->get_symbols()
                                 ->candidate_of(holder_of(named->module,
                                                          named->candidate));

        if (declared == 0) {
            fail("a member of 'super' whose class could not be named");
            return;
        }

        out << self << "->" << name_of(named->module, declared) << "::"
            << name_at(module, right);
        return;
    }

    // Record 0071: a method named where a value goes, bound to the left. The
    // value is record 0058's pair, holding what the method is called on --
    // its address, or the pointer it already is -- and an adapter that calls
    // the method through it, virtually, as any call of a method is
    if (as_value != INVALID_TYPE
        && compilation->get_module(module)->get_types()->get_type(as_value)
                   ->kind == TYPE_FUNCTION
        && named->candidate != 0
        && (SymbolKind) compilation->get_module(named->module)->get_symbols()
                   ->get_candidate(named->candidate)->kind
               == SYMBOL_FUNCTION) {
        u32 held = type_at(module, left);
        TypeTable* types = compilation->get_module(module)->get_types();
        bool pointer = arrow || (held != INVALID_TYPE
                                 && types->get_type(types->value_of(held))
                                            ->kind == TYPE_POINTER);

        out << function_type_name(module, as_value) << "{(void *) "
            << (pointer ? "" : "&");
        emit_operand(module, left, 3);
        out << ", &"
            << bound_adapter_of(named->module, named->candidate, module,
                                as_value)
            << "}";
        return;
    }

    emit_operand(module, left, 2);
    out << (arrow ? "->" : ".");

    // record 0055's generic method: the type arguments were the type phase's
    // business and what is left is the name they picked a clone with, which
    // is what carries the resolution
    if (kind_of(module, right) == AST_GENERIC_NAME) {
        right = child_of(module, right, 0);
    }

    std::string name = name_at(module, right);

    out << (name.size() > 0 ? name : text_of(module, right));
}

// whether this expression is the NAME of an enum -- an identifier that names
// the declaration itself, and not a value of it
bool Emitter::names_an_enum(u32 module_index, u32 node) {
    // 'Option<i32>.None' names the clone, and the typer recorded it on the
    // generic name as a whole
    if (node == 0 || (kind_of(module_index, node) != AST_IDENTIFIER
                      && kind_of(module_index, node) != AST_GENERIC_NAME)) {
        return false;
    }

    Module* module = compilation->get_module(module_index);
    Resolution* found = module->get_resolutions()->get(node);

    if (found->candidate == 0) {
        return false;
    }

    return compilation->get_module(found->module)->get_symbols()
               ->get_candidate(found->candidate)->kind == SYMBOL_ENUM;
}

// What a variant is in C++, which is the enum's shape and nothing about how
// it was written: a scoped enumerator when nothing in the enum carries a
// payload, and otherwise a call to the variant's maker -- with its
// parentheses here when it carries nothing, since no call will add them, and
// without when it does, since the call around it will
void Emitter::emit_variant(u32 holder, u32 declaration, u32 member,
                           bool as_a_call) {
    Module* owner = compilation->get_module(holder);
    u32 named = owner->get_symbols()->candidate_of(declaration);
    u32 candidate = member == 0 ? 0 : owner->get_symbols()->candidate_of(member);

    if (named == 0 || candidate == 0) {
        fail("a variant of an enum that declares none");
        return;
    }

    if (!carries_a_payload(holder, declaration)) {
        out << name_of(holder, named) << "::" << name_of(holder, candidate);
        return;
    }

    // a variant that carries something is the callee of a call that writes
    // its own parentheses; one written as a value has to be given them, and
    // a payload with a default is exactly that shape
    out << name_of(holder, named) << "_" << name_of(holder, candidate)
        << (as_a_call ? "" : "()");
}

// the enum a variant's candidate belongs to: the owner of the scope that
// holds it, which is the way back a bare 'Click' has and a written
// 'Action.Click' does not need
u32 Emitter::enum_of_variant(u32 holder, u32 candidate) {
    SymbolTable* table = compilation->get_module(holder)->get_symbols();

    for (u32 scope = 1; scope < table->get_scope_count(); scope++) {
        for (u32 symbol = table->get_scope(scope)->symbols; symbol != 0;
             symbol = table->get_symbol(symbol)->sibling_or_next) {
            for (u32 one = table->get_symbol(symbol)->candidates; one != 0;
                 one = table->get_candidate(one)->next_candidate) {
                if (one == candidate) {
                    return table->get_scope(scope)->owner;
                }
            }
        }
    }

    return 0;
}

// the declaration of the enum an expression names, and the module it lives in
u32 Emitter::enum_of(u32 module_index, u32 node, u32& holder) {
    Module* module = compilation->get_module(module_index);
    Resolution* found = module->get_resolutions()->get(node);

    if (found->candidate == 0) {
        return 0;
    }

    holder = found->module;

    return compilation->get_module(found->module)->get_symbols()
        ->get_candidate(found->candidate)->ast_node;
}

// the member of that enum this name means, which is where its payload is read
// from
u32 Emitter::variant_of(u32 holder, u32 declaration, u32 module_index,
                        u32 name) {
    AstQuery theirs;
    std::string wanted = text_of(module_index, name);

    theirs.set_module(compilation->get_module(holder));

    for (u32 member : theirs.get_variants(declaration)) {
        if (theirs.get_declaration_name(member) == wanted) {
            return member;
        }
    }

    return 0;
}

// A bare name that means a field or a method of the class the code is inside
// -- its own or a base's, record 0020 -- has to be written 'this->' in C++,
// which has no such lookup for a member from a free position
void Emitter::emit_identifier(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    Resolution* found = module->get_resolutions()->get(node);
    std::string name = name_at(module_index, node);

    if (name.size() == 0) {
        fail("'" + text_of(module_index, node) + "' names no declaration");
        return;
    }

    // Record 0058: a 'def' named where a value goes. The name of one being
    // CALLED is never typed -- the call chooses among candidates and writes
    // only which one won -- so a function type recorded on the name is the
    // mark that it stands for a value here
    u32 as_value = type_at(module_index, node);

    if (as_value != INVALID_TYPE
        && module->get_types()->get_type(as_value)->kind == TYPE_FUNCTION
        && (SymbolKind) compilation->get_module(found->module)->get_symbols()
                   ->get_candidate(found->candidate)->kind
               == SYMBOL_FUNCTION) {
        // record 0071: a method named bare inside its class is bound to
        // the object the method around it was called on
        if (holder_of(found->module, found->candidate) != 0) {
            out << function_type_name(module_index, as_value) << "{(void *) "
                << self << ", &"
                << bound_adapter_of(found->module, found->candidate,
                                    module_index, as_value)
                << "}";
            return;
        }

        out << function_type_name(module_index, as_value) << "{nullptr, &"
            << adapter_of(found->module, found->candidate, module_index,
                          as_value)
            << "}";
        return;
    }

    // a bare 'Click', which record 0009's search finds last: it is a variant
    // and not a name, and what it is in C++ is the enum's business
    if (found->candidate != 0
        && (SymbolKind) compilation->get_module(found->module)->get_symbols()
                   ->get_candidate(found->candidate)->kind == SYMBOL_VARIANT) {
        u32 declaration = enum_of_variant(found->module, found->candidate);

        if (declaration != 0) {
            emit_variant(found->module, declaration,
                         compilation->get_module(found->module)->get_symbols()
                             ->get_candidate(found->candidate)->ast_node,
                         false);
            return;
        }
    }

    if (found->module == module_index) {
        SymbolKind kind = (SymbolKind) module->get_symbols()
                              ->get_candidate(found->candidate)->kind;

        if (kind == SYMBOL_FIELD
            || (kind == SYMBOL_FUNCTION
                && holder_of(module_index, found->candidate) != 0)) {
            out << self << "->";
        }
    }

    out << name;
}

std::string Emitter::function_type_name(u32 module_index, u32 type) {
    TypeTable* types = compilation->get_module(module_index)->get_types();
    std::string key = mangle_type(module_index, type);
    std::string name = "h_fn_" + key;

    if (!function_types.insert(key).second) {
        return name;
    }

    std::vector<u32> parameters = types->get_arguments(type);
    u32 result = parameters.back();

    parameters.pop_back();

    for (u32 one : types->get_arguments(type)) {
        declare_enum_early(module_index, one);
    }

    // everything this names is written before it is: a function type among
    // the parameters is declared by asking for its name, right here
    std::string gives = declare(module_index, result, "");
    std::string takes = "void *";
    std::string named = name + " f";
    std::string passes = "f.env";

    for (u32 i = 0; i < parameters.size(); i++) {
        std::string argument = "a" + std::to_string(i);

        takes += ", " + declare(module_index, parameters[i], "");
        named += ", " + declare(module_index, parameters[i], argument);
        passes += ", " + argument;
    }

    functions << "struct " << name << " {\n"
              << "    void *env;\n"
              << "    " << gives << " (*call)(" << takes << ");\n"
              << "};\n\n";

    callables << "static inline " << gives << " " << name << "_call("
              << named << ") {\n"
              << "    return f.call(" << passes << ");\n"
              << "}\n\n";

    return name;
}

void Emitter::declare_enum_early(u32 module_index, u32 type) {
    TypeTable* types = compilation->get_module(module_index)->get_types();
    Type* entry = types->get_type(type);

    if (entry->kind == TYPE_POINTER || entry->kind == TYPE_REFERENCE) {
        declare_enum_early(module_index,
                           types->get_argument(entry->first_argument));
        return;
    }

    if (entry->kind != TYPE_NAMED) {
        return;
    }

    Candidate* found = compilation->get_module(entry->module)->get_symbols()
                           ->get_candidate(entry->subject);

    if ((SymbolKind) found->kind != SYMBOL_ENUM
        || !early_enums.insert(std::make_pair(entry->module, entry->subject))
                .second) {
        return;
    }

    // the two shapes record 0043 writes an enum as, declared the way each is
    // defined: a tagged union is a struct, and one with no payload is a
    // scoped enum over its tag type
    if (carries_a_payload(entry->module, found->ast_node)) {
        functions << "struct " << name_of(entry->module, entry->subject)
                  << ";\n";
    } else {
        functions << "enum class " << name_of(entry->module, entry->subject)
                  << " : " << tag_type(entry->module, found->ast_node)
                  << ";\n";
    }
}

std::string Emitter::adapter_of(u32 module_index, u32 candidate,
                                u32 value_module, u32 type) {
    std::string target = name_of(module_index, candidate);
    std::string name = target + "_as_value";

    if (!adapters.insert(name).second) {
        return name;
    }

    TypeTable* types = compilation->get_module(value_module)->get_types();
    std::vector<u32> parameters = types->get_arguments(type);
    u32 result = parameters.back();
    std::string passes;

    parameters.pop_back();

    callables << "static " << declare(value_module, result, "") << " " << name
              << "(void *";

    for (u32 i = 0; i < parameters.size(); i++) {
        std::string argument = "a" + std::to_string(i);

        callables << ", " << declare(value_module, parameters[i], argument);
        passes += (i > 0 ? ", " : "") + argument;
    }

    callables << ") {\n"
              << "    return " << target << "(" << passes << ");\n"
              << "}\n\n";

    return name;
}

// Record 0071: what a method bound to an object is called through. 'self' is
// what the pair holds, the object's address, and the call goes through its
// class's pointer so an override is the one reached
std::string Emitter::bound_adapter_of(u32 module_index, u32 candidate,
                                      u32 value_module, u32 type) {
    u32 holder = compilation->get_module(module_index)->get_symbols()
                     ->candidate_of(holder_of(module_index, candidate));
    std::string owner = name_of(module_index, holder);
    std::string target = name_of(module_index, candidate);
    std::string name = owner + "_" + target + "_bound";

    if (!adapters.insert(name).second) {
        return name;
    }

    TypeTable* types = compilation->get_module(value_module)->get_types();
    std::vector<u32> parameters = types->get_arguments(type);
    u32 result = parameters.back();
    std::string passes;

    parameters.pop_back();

    callables << "static " << declare(value_module, result, "") << " " << name
              << "(void *self";

    for (u32 i = 0; i < parameters.size(); i++) {
        std::string argument = "a" + std::to_string(i);

        callables << ", " << declare(value_module, parameters[i], argument);
        passes += (i > 0 ? ", " : "") + argument;
    }

    callables << ") {\n"
              << "    return ((" << owner << " *) self)->" << target << "("
              << passes << ");\n"
              << "}\n\n";

    return name;
}

std::string Emitter::closure_name(u32 module_index, u32 node) {
    return "h" + std::to_string(module_index) + "_closure_"
         + std::to_string(node);
}

std::vector<u32> Emitter::captures_of(u32 module_index, u32 closure,
                                      bool& uses_self) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    Ast* ast = module->get_ast();
    u32 own = table->scope_owned_by(closure);
    std::set<u32> inside;
    std::set<u32> seen;
    std::vector<u32> found;
    std::vector<u32> pending;

    uses_self = false;

    // what is declared inside is its own, at any depth, and what is declared
    // at module scope is a global, reached without being captured
    for (u32 scope = 1; scope < table->get_scope_count(); scope++) {
        bool within = scope == table->get_module_scope();

        for (u32 at = scope; at != 0 && !within;
             at = table->get_scope(at)->parent) {
            within = at == own;
        }

        if (!within) {
            continue;
        }

        for (u32 symbol = table->get_scope(scope)->symbols; symbol != 0;
             symbol = table->get_symbol(symbol)->sibling_or_next) {
            for (u32 one = table->get_symbol(symbol)->candidates; one != 0;
                 one = table->get_candidate(one)->next_candidate) {
                inside.insert(one);
            }
        }
    }

    pending.push_back(closure);

    while (pending.size() > 0) {
        u32 node = pending.back();
        AstNodeKind kind = (AstNodeKind) ast->get_node(node)->get_kind();

        pending.pop_back();

        if (kind == AST_THIS || kind == AST_SUPER) {
            uses_self = true;
        }

        if (kind == AST_IDENTIFIER) {
            Resolution* named = module->get_resolutions()->get(node);

            if (named->candidate != 0 && named->module == module_index) {
                SymbolKind what = (SymbolKind) table->get_candidate(
                                      named->candidate)->kind;

                if ((what == SYMBOL_VARIABLE || what == SYMBOL_PARAM)
                    && inside.count(named->candidate) == 0
                    && seen.insert(named->candidate).second) {
                    found.push_back(named->candidate);
                }

                if (what == SYMBOL_FIELD
                    || (what == SYMBOL_FUNCTION
                        && holder_of(module_index, named->candidate) != 0)) {
                    uses_self = true;
                }
            }
        }

        // the right side of a '.' is a member of whatever the left side is,
        // and never something the closure reaches by itself
        u32 last = 0;

        for (u32 child = ast->get_node(node)->get_children(); child != 0;
             child = ast->get_node(child)->get_sibling()) {
            if ((kind == AST_DOT || kind == AST_ARROW) && last != 0) {
                break;
            }

            pending.push_back(child);
            last = child;
        }
    }

    // the walk above is last in, first out; the source order is kinder to
    // whoever reads the struct
    std::vector<u32> ordered;

    for (u32 one : found) {
        ordered.insert(ordered.begin(), one);
    }

    return ordered;
}

void Emitter::closures_inside(u32 module_index, u32 node,
                              std::vector<u32>& found) {
    Ast* ast = compilation->get_module(module_index)->get_ast();

    for (u32 child = node == 0 ? 0 : ast->get_node(node)->get_children();
         child != 0; child = ast->get_node(child)->get_sibling()) {
        if (ast->get_node(child)->get_kind() == AST_CLOSURE) {
            found.push_back(child);
            continue;
        }

        closures_inside(module_index, child, found);
    }
}

void Emitter::declare_environments(u32 module_index, u32 body) {
    std::vector<u32> found;

    closures_inside(module_index, body, found);

    for (u32 closure : found) {
        bool uses_self = false;

        define_closure(module_index, closure);

        if (captures_of(module_index, closure, uses_self).size() > 0
            || uses_self) {
            std::string name = closure_name(module_index, closure);

            line(name + "_captured " + name + "_env;");
        }
    }
}

void Emitter::define_closure(u32 module_index, u32 node) {
    if (!closures.insert(std::make_pair(module_index, node)).second) {
        return;
    }

    Module* module = compilation->get_module(module_index);
    TypeTable* types = module->get_types();
    SymbolTable* table = module->get_symbols();
    u32 type = type_at(module_index, node);
    std::string name = closure_name(module_index, node);
    bool uses_self = false;
    AstQuery query;

    if (type == INVALID_TYPE) {
        fail("a closure that was never typed");
        return;
    }

    query.set_module(module);

    std::vector<u32> captures = captures_of(module_index, node, uses_self);
    std::vector<u32> parameters = query.get_closure_parameters(node);
    u32 result = types->get_arguments(type).back();
    std::string owner;

    if (uses_self) {
        if (method_holder == 0) {
            fail("a closure reads 'this' outside a method");
            return;
        }

        owner = name_of(module_index, table->candidate_of(method_holder));
    }

    // the environment: one pointer per captured name, under that name
    if (captures.size() > 0 || uses_self) {
        callables << "struct " << name << "_captured {\n";

        for (u32 one : captures) {
            u32 held = types->value_of(table->get_candidate(one)->type);

            callables << "    "
                      << declare(module_index, types->pointer(held),
                                 name_of(module_index, one))
                      << ";\n";
        }

        if (uses_self) {
            callables << "    " << owner << " *h_self;\n";
        }

        callables << "};\n\n";
    }

    std::string signature = declare(module_index, result, "") + " " + name
                          + "(void *h_env";

    for (u32 parameter : parameters) {
        u32 candidate = table->candidate_of(parameter);

        signature += ", "
                   + declare(module_index,
                             table->get_candidate(candidate)->type,
                             name_of(module_index, candidate));
    }

    signature += ")";
    callables << "static " << signature << ";\n\n";

    // The body goes to a buffer of its own, and the one being written is set
    // aside meanwhile: this is reached from the middle of another body. Every
    // captured name is bound, by reference, under the name it has outside --
    // so the body is written exactly as it would be there
    std::ostringstream held;
    u32 held_indentation = indentation;
    std::string held_self = self;
    u32 held_returning = returning;

    // a closure's 'return' gives back the closure's value, and the enclosing
    // function's type is not its business
    returning = INVALID_TYPE;

    held.swap(out);
    indentation = 1;

    out << "static " << signature << " {\n";

    if (captures.size() > 0 || uses_self) {
        line(name + "_captured *h_captured = (" + name + "_captured *) h_env;");
    }

    for (u32 one : captures) {
        u32 value = types->value_of(table->get_candidate(one)->type);
        std::string local = name_of(module_index, one);

        line(declare(module_index, types->reference(value), local)
             + " = *h_captured->" + local + ";");
    }

    if (uses_self) {
        line(owner + " *h_self = h_captured->h_self;");
        self = "h_self";
    }

    declare_environments(module_index, query.get_block(node));

    u32 back = query.get_given_back(node);

    if (back != 0 && result != types->builtin(BUILTIN_VOID)) {
        // what the sugar built in front of the one expression -- the String
        // a '${}' in it becomes -- and then the expression, given back
        for (u32 before = child_of(module_index, query.get_block(node), 0);
             before != 0 && before != back;
             before = compilation->get_module(module_index)->get_ast()
                          ->get_node(before)->get_sibling()) {
            emit_statement(module_index, before);
        }

        out << std::string(indentation * 4, ' ') << "return ";

        if (!emit_construction(module_index, back)) {
            emit_expression(module_index, back);
        }

        out << ";\n";
    } else {
        emit_block(module_index, query.get_block(node));
    }

    out << "}\n\n";
    closure_bodies << out.str();

    out.swap(held);
    indentation = held_indentation;
    self = held_self;
    returning = held_returning;
}

void Emitter::emit_closure(u32 module_index, u32 node) {
    u32 type = type_at(module_index, node);
    std::string name = closure_name(module_index, node);
    bool uses_self = false;

    define_closure(module_index, node);

    if (type == INVALID_TYPE) {
        return;
    }

    std::vector<u32> captures = captures_of(module_index, node, uses_self);
    std::string value = function_type_name(module_index, type);

    if (captures.size() == 0 && !uses_self) {
        out << value << "{nullptr, &" << name << "}";
        return;
    }

    // filled in where it is written, with addresses: nothing here has a side
    // effect, so this is right inside a condition, an 'and', anywhere
    out << "(";

    for (u32 one : captures) {
        std::string local = name_of(module_index, one);

        out << name << "_env." << local << " = &" << local << ", ";
    }

    if (uses_self) {
        out << name << "_env.h_self = " << self << ", ";
    }

    out << value << "{&" << name << "_env, &" << name << "})";
}

void Emitter::emit_call(u32 module_index, u32 node) {
    u32 holder = module_index;
    u32 candidate = called_candidate(module_index, node, holder);
    u32 callee = child_of(module_index, node, 0);

    // Record 0053. 'super(...)' is the base's own 'init', called qualified so
    // that it is exactly the base's and not an override of it -- the same
    // reason record 0026's constructors name their class. What runs it is
    // this body, after C++ has already built the base sub-object with the
    // do-nothing default constructor 'emit_structors' writes for it
    if (kind_of(module_index, callee) == AST_SUPER) {
        Module* holding = compilation->get_module(module_index);
        Resolution* chosen = holding->get_resolutions()->get(node);

        if (chosen->candidate == 0) {
            fail("a 'super' whose 'init' was never chosen");
            return;
        }

        // 'holder_of' gives back the declaration's **node**, and 'name_of'
        // wants its candidate. Handing the node straight over named whatever
        // candidate sat at that index -- which here was Circle itself, so the
        // 'init' called itself and the program overflowed its stack
        u32 base = compilation->get_module(chosen->module)->get_symbols()
                       ->candidate_of(holder_of(chosen->module,
                                                chosen->candidate));

        if (base == 0) {
            fail("a 'super' whose base could not be named");
            return;
        }

        out << "this->" << name_of(chosen->module, base) << "::"
            << name_of(chosen->module, chosen->candidate);
        emit_call_arguments(module_index, child_of(module_index, node, 1),
                            chosen->module, chosen->candidate);
        return;
    }

    // Record 0045, and it is the same shape the variant below is: a call
    // whose callee names a TYPE writes the type's own name and then the
    // parentheses about to be written are the constructor's.
    //
    // The 'init' the typer chose is written on the CALL and not on the name,
    // the way record 0026 writes it on a 'new' -- so it is read here and
    // handed to the arguments, which is what converts them
    if (is_a_constructing_call(module_index, node)) {
        Module* holding = compilation->get_module(module_index);
        u32 made = type_at(module_index, node);
        Type* entry = holding->get_types()->get_type(made);
        Resolution* chosen = holding->get_resolutions()->get(node);

        // 'i32(x)'. A builtin has no constructor to call, so this is the cast
        // it is, written exactly as an 'x as i32' is written
        if (entry->kind == TYPE_BUILTIN) {
            out << "(" << type_name(module_index, made) << ")(";
            emit_expression(module_index,
                            child_of(module_index,
                                     child_of(module_index, node, 1), 0));
            out << ")";
            return;
        }

        out << name_of(entry->module, entry->subject);
        emit_call_arguments(module_index, child_of(module_index, node, 1),
                            chosen->module, chosen->candidate);
        return;
    }

    // Record 0058: a call through a value of type 'A -> R'. The typer types
    // the callee only when it is a value, never when it names a 'def', so a
    // function type recorded on it says which call this is. Written through
    // the type's helper, so the callee is evaluated once
    u32 through = type_at(module_index, callee);
    TypeTable* types = compilation->get_module(module_index)->get_types();

    if (through != INVALID_TYPE
        && types->get_type(through)->kind == TYPE_FUNCTION) {
        std::vector<u32> parameters = types->get_arguments(through);
        u32 written = 0;
        u32 list = child_of(module_index, node, 1);

        out << function_type_name(module_index, through) << "_call(";
        emit_expression(module_index, callee);

        for (u32 argument = list == 0 ? 0 : child_of(module_index, list, 0);
             argument != 0;
             argument = compilation->get_module(module_index)->get_ast()
                            ->get_node(argument)->get_sibling()) {
            out << ", ";
            emit_given(module_index, module_index, parameters[written],
                       argument);
            written++;
        }

        out << ")";
        return;
    }

    // a variant of an enum is a maker, and the parentheses about to be
    // written are its own -- so the callee is written without them
    if (candidate != 0
        && (SymbolKind) compilation->get_module(holder)->get_symbols()
                   ->get_candidate(candidate)->kind == SYMBOL_VARIANT) {
        u32 declaration = enum_of_variant(holder, candidate);

        if (declaration != 0) {
            emit_variant(holder, declaration,
                         compilation->get_module(holder)->get_symbols()
                             ->get_candidate(candidate)->ast_node,
                         true);
            emit_call_arguments(module_index, child_of(module_index, node, 1),
                                holder, candidate);
            return;
        }
    }

    emit_operand(module_index, callee, 2);
    emit_call_arguments(module_index, child_of(module_index, node, 1), holder,
                        candidate);
}

void Emitter::emit_given(u32 module_index, u32 holder, u32 wanted,
                         u32 node) {
    Module* module = compilation->get_module(module_index);

    // already a local of its own, built and converted when it was hoisted
    if (hoisted.count(std::make_pair(module_index, node)) > 0) {
        emit_expression(module_index, node);
        return;
    }

    if (emit_conversion(module_index, holder, wanted, node)) {
        return;
    }

    if (!module->held_in_temporary(node)) {
        emit_expression(module_index, node);
        return;
    }

    // a temporary is an rvalue and C++ binds one only to a 'const T&', so it
    // is bound to that and the 'const' taken off: the reference is a plain
    // one, as Haard's is
    std::string held = type_name(
        module_index, module->get_types()->value_of(type_at(module_index, node)));

    out << "const_cast<" << held << "&>(static_cast<const " << held << "&>(";
    emit_expression(module_index, node);
    out << "))";
}

// A binding is the one place a temporary has to outlive its statement: 'let
// x : i32& = 2' goes on referring to its 2. So each is written as a local of
// its own first -- the elements of a tuple before the tuple, since the tuple
// is built out of them -- and the binding then names it
void Emitter::hoist_temporaries(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);

    if (node == 0) {
        return;
    }

    if (kind_of(module_index, node) == AST_TUPLE) {
        for (u32 child = child_of(module_index, node, 0); child != 0;
             child = module->get_ast()->get_node(child)->get_sibling()) {
            hoist_temporaries(module_index, child);
        }
    }

    if (!module->held_in_temporary(node)) {
        return;
    }

    std::string name = "__rt" + std::to_string(constant_count++);
    u32 type = module->get_types()->value_of(type_at(module_index, node));

    out << std::string(indentation * 4, ' ')
        << declare(module_index, type, name) << "(";
    emit_expression(module_index, node);
    out << ");\n";

    hoisted[std::make_pair(module_index, node)] = name;
}

void Emitter::emit_call_arguments(u32 module_index, u32 arguments, u32 holder,
                                  u32 candidate) {
    Module* module = compilation->get_module(module_index);
    u32 written = 0;

    out << "(";

    for (u32 argument = arguments == 0
                            ? 0
                            : child_of(module_index, arguments, 0);
         argument != 0;
         argument = module->get_ast()->get_node(argument)->get_sibling()) {
        out << (written > 0 ? ", " : "");

        u32 wanted = candidate == 0
                         ? INVALID_TYPE
                         : raw_parameter_of(holder, candidate, written);

        emit_given(module_index, holder, wanted, argument);
        written++;
    }

    out << ")";
}

u32 Emitter::second_child_of(u32 module, u32 node) {
    return child_of(module, node, 1);
}

// the name a candidate was declared under, found in the table rather than in
// the tree. Only a 'case' capture needs it, and it needs it because several
// of them point at one node
std::string Emitter::name_in_table(u32 module_index, u32 candidate) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();

    for (u32 scope = 1; scope < table->get_scope_count(); scope++) {
        for (u32 symbol = table->get_scope(scope)->symbols; symbol != 0;
             symbol = table->get_symbol(symbol)->sibling_or_next) {
            for (u32 one = table->get_symbol(symbol)->candidates; one != 0;
                 one = table->get_candidate(one)->next_candidate) {
                if (one == candidate) {
                    return std::string(module->get_strings()->get_text(
                        table->get_symbol(symbol)->name));
                }
            }
        }
    }

    return "";
}

std::string Emitter::name_of(u32 module, u32 candidate) {
    Module* owner = compilation->get_module(module);
    Candidate* found = owner->get_symbols()->get_candidate(candidate);
    AstQuery query;
    std::string source;
    std::string clean;

    query.set_module(owner);

    // the declaration's name and not its token: a function's token is the
    // 'def' that opened it, which every function in the program shares
    source = query.get_declaration_name(found->ast_node);

    // A 'case' capture points at the **switch**, since from a name there is
    // no way back to the subject it comes out of -- so the tree says
    // 'switch' and the name has to come from the symbol that holds it
    if (owner->get_ast()->get_node(found->ast_node)->get_kind()
        == AST_SWITCH) {
        source = name_in_table(module, candidate);
    }

    if (source.size() == 0) {
        source = std::string(owner->get_token_value(
            owner->get_ast()->get_node(found->ast_node)->get_token()));
    }

    // Record 0055. A method is named by its own name and its parameters and
    // by nothing else, which is what makes an override carry one C++ name --
    // and a clone of a generic method is a copy of the declaration, token and
    // all, so every instantiation of one would answer to that same name.
    // 'make<i32>' and 'make<f64>' differ in nothing a parameter can show.
    //
    // The symbol table holds the name that IS one per instantiation: record
    // 0002's unwritable 'make#3', the argument by its type index in the module
    // that declares it -- which is the module this is always asked with, so
    // the definition and every call site write the same thing. The cleaner
    // below turns the '#' into an underscore
    if (holder_of(module, candidate) != 0
        && owner->get_instantiation(candidate) != nullptr) {
        std::string bound = name_in_table(module, candidate);

        if (bound.size() > 0) {
            source = bound;
        }
    }

    // the source name is carried only so a reader of the C++ can find their
    // way back; what makes the name unique is the two indices in front of it
    //
    // Except for record 0034's operators, where it is load-bearing: 'operator+'
    // and 'operator-' both fold to 'operator_' if every punctuation character
    // becomes an underscore, and two operators of one class taking one
    // parameter of one type would then be one C++ name. So each gets a word
    for (char letter : source) {
        if ((letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z')
            || (letter >= '0' && letter <= '9')) {
            clean += letter;
            continue;
        }

        switch (letter) {
        case '[': clean += "_at"; break;
        case ']': break;
        case '+': clean += "_plus"; break;
        case '-': clean += "_minus"; break;
        case '*': clean += "_times"; break;
        case '/': clean += "_over"; break;
        case '%': clean += "_mod"; break;
        case '=': clean += "_eq"; break;
        case '!': clean += "_not"; break;
        case '<': clean += "_lt"; break;
        case '>': clean += "_gt"; break;
        default: clean += '_'; break;
        }
    }

    // A **method** is named by what makes it one method and not another, which
    // record 0020 already says: its own name and its parameters. Two classes
    // in a chain writing the same pair are the same method written twice, and
    // in C++ they have to carry the same name or the derived one declares a
    // second virtual function instead of overriding the first -- which
    // compiles, runs, and calls the wrong body.
    //
    // Nothing else is needed to make it unique: a method lives inside its
    // struct, so two unrelated classes may both have one, and two in the same
    // class with the same parameters are record 0012's ambiguity and already
    // an error.
    if (holder_of(module, candidate) != 0) {
        return "m_" + clean + mangle_parameters(module, candidate);
    }

    // everything else is named by where it is declared. Record 0010 puts two
    // versions of one library in one program, so the source name is not unique
    // and the two indices are what make it so
    return "h" + std::to_string(module) + "_" + std::to_string(candidate) + "_"
         + clean;
}

// The parameters of a method, as a string that is the same in every module
// that can see them. It has to be: a base in one module and a derived in
// another must agree, and a type index does not cross a module boundary while
// the pair a named type carries -- record 0016 writes the module down -- does
std::string Emitter::mangle_parameters(u32 module_index, u32 candidate) {
    Module* module = compilation->get_module(module_index);
    u32 signature = module->get_symbols()->get_candidate(candidate)->type;
    std::string out;

    if (signature == INVALID_TYPE) {
        return "";
    }

    std::vector<u32> written = module->get_types()->get_arguments(signature);

    // the return is the last one and record 0012 keeps it out of what makes
    // two overloads different, so it is out of the name too -- which is also
    // what lets record 0020's covariant return work
    written.pop_back();

    for (u32 parameter : written) {
        out += "_" + mangle_type(module_index, parameter);
    }

    return out;
}

std::string Emitter::mangle_type(u32 module_index, u32 type) {
    if (type == INVALID_TYPE) {
        return "x";
    }

    TypeTable* types = compilation->get_module(module_index)->get_types();
    Type* entry = types->get_type(type);
    u32 inside = entry->argument_count > 0
                     ? types->get_argument(entry->first_argument)
                     : INVALID_TYPE;

    switch ((TypeKind) entry->kind) {
    case TYPE_BUILTIN:
        return "b" + std::to_string(entry->subject);

    case TYPE_NAMED:
        return "n" + std::to_string(entry->module) + "c"
             + std::to_string(entry->subject);

    case TYPE_POINTER:
        return "p" + mangle_type(module_index, inside);

    case TYPE_REFERENCE:
        return "r" + mangle_type(module_index, inside);

    case TYPE_MOVE_REFERENCE:
        return "m" + mangle_type(module_index, inside);

    case TYPE_ARRAY:
        return "a" + std::to_string(entry->subject)
             + mangle_type(module_index, inside);

    // record 0067: the same shape, which is what makes a tuple's name its
    // type in every module
    case TYPE_TUPLE: {
        std::string spelled = "t" + std::to_string(entry->argument_count);

        for (u32 one : types->get_arguments(type)) {
            spelled += mangle_type(module_index, one);
        }

        return spelled;
    }

    // record 0058: how many it holds, then each of them, the return last --
    // so no two function types can spell the same
    case TYPE_FUNCTION: {
        std::string spelled = "f" + std::to_string(entry->argument_count);

        for (u32 one : types->get_arguments(type)) {
            spelled += mangle_type(module_index, one);
        }

        return spelled;
    }

    default:
        break;
    }

    return "x";
}

std::string Emitter::name_at(u32 module, u32 node) {
    Resolution* found =
        compilation->get_module(module)->get_resolutions()->get(node);

    if (found->candidate == 0) {
        return "";
    }

    return name_of(found->module, found->candidate);
}

std::string Emitter::cpp_type(u32 module, u32 type) {
    return declare(module, type, "");
}

std::string Emitter::cpp_name(u32 module, u32 candidate) {
    return name_of(module, candidate);
}

std::string Emitter::type_name(u32 module, u32 type) {
    return declare(module, type, "");
}

// One string and not two, because C++ writes an array's length after the name
// it belongs to. Everything that declares anything goes through here
void Emitter::emit_initialiser(u32 module_index, u32 expression) {
    if (kind_of(module_index, expression) != AST_ARRAY) {
        emit_expression(module_index, expression);
        return;
    }

    Module* module = compilation->get_module(module_index);
    u32 written = 0;

    out << "{";

    for (u32 element = child_of(module_index, expression, 0); element != 0;
         element = module->get_ast()->get_node(element)->get_sibling()) {
        out << (written > 0 ? ", " : "");
        emit_expression(module_index, element);
        written++;
    }

    out << "}";
}

void Emitter::emit_array_literal(u32 module_index, u32 node, u32 type,
                                 const std::string& name) {
    Module* module = compilation->get_module(module_index);
    u32 first = child_of(module_index, node, 0);

    // an empty one is made of no fixed array at all, so it is one call with
    // nothing to point at: the constructor's loop runs zero times and never
    // reads the pointer
    if (first == 0) {
        out << std::string(indentation * 4, ' ')
            << declare(module_index, type, name) << "(nullptr, 0);\n";
        return;
    }

    // what the array holds is the value, even of an element that refers to one
    u32 element = module->get_types()->value_of(type_at(module_index, first));
    Resolution* built = module->get_resolutions()->get(node);

    // Nothing recorded means the literal is the value itself, and then the
    // library invariant is asked here -- here is where every signature exists:
    // 'Array<T>' has an 'init' taking a pointer and a count, and a bracket
    // literal is one call to it
    if (built->candidate == 0) {
        Type* entry = compilation->get_module(module_index)->get_types()
                          ->get_type(type);

        if (entry->kind != TYPE_NAMED
            || !takes_two(entry->module, entry->subject, "init")) {
            fail("an array literal is one call to an 'init' taking a pointer "
                 "and a count, and the class it builds declares none");
            return;
        }
    }

    std::string fixed = "__fx" + std::to_string(constant_count++);
    u32 count = 0;
    bool constant = true;

    for (u32 child = first; child != 0;
         child = module->get_ast()->get_node(child)->get_sibling()) {
        constant = constant && is_constant_literal(module_index, child);
        count++;
    }

    // where the fixed array goes, and it is the whole of what record 0036's
    // successor decided: a constant one at file scope, so a literal written
    // in a loop is built once and needs nothing hoisted
    std::ostringstream elements;
    u32 written = 0;
    std::ostringstream* keep = &out;

    for (u32 child = first; child != 0;
         child = module->get_ast()->get_node(child)->get_sibling()) {
        elements << (written > 0 ? ", " : "");

        std::swap(out, elements);
        emit_expression(module_index, child);
        std::swap(out, elements);

        written++;
    }

    (void) keep;

    std::string array = declare(module_index, element,
                                fixed + "[" + std::to_string(count) + "]")
                      + " = {" + elements.str() + "};\n";

    if (constant) {
        constants << "static " << array;
    } else {
        out << std::string(indentation * 4, ' ') << array;
    }

    // What the literal becomes. With nothing recorded it is its own class and
    // the fixed array is what builds it; with a constructor recorded, a
    // **written** class type is taking it, and which of the two shapes that
    // constructor has decides whether anything sits in between
    if (built->candidate != 0
        && parameters_of(built->module, built->candidate) == 1) {
        // one parameter, so it takes a whole value: that value is built
        // first, into a name, because C++ will not bind a temporary to the
        // reference the parameter almost certainly is
        u32 middle = parameter_of(built->module, built->candidate, 0);
        std::string held = "__ar" + std::to_string(constant_count++);

        out << std::string(indentation * 4, ' ')
            << declare(built->module, middle, held) << "(" << fixed << ", "
            << count << ");\n";

        out << std::string(indentation * 4, ' ')
            << declare(module_index, type, name) << "(" << held << ");\n";

        return;
    }

    out << std::string(indentation * 4, ' ')
        << declare(module_index, type, name) << "(" << fixed << ", " << count
        << ");\n";
}

// how many parameters this function's signature holds. Record 0016 puts the
// return type last, so it is one fewer than the arguments
// Record 0041. A symbol is an interned name: the first time one is written
// it takes an entry in the table, and every ':foo' after that is the same
// entry. The name is what the source wrote without its ':' and without the
// quotes a spaced one carries, so ':foo' and :'foo' are one symbol.
u32 Emitter::symbol_entry(const std::string& written) {
    std::string name = written;

    if (name.size() > 0 && name[0] == ':') {
        name = name.substr(1);
    }

    if (name.size() >= 2
        && (name.front() == '\'' || name.front() == '"')
        && name.back() == name.front()) {
        name = name.substr(1, name.size() - 2);
    }

    auto found = symbols.find(name);

    if (found != symbols.end()) {
        return found->second;
    }

    u32 entry = (u32) symbols.size();

    symbols[name] = entry;

    return entry;
}

// The table itself, and both halves of it are const: nothing may write
// through an entry and nothing may point an entry somewhere else. That is
// what lets a symbol be compared as a pointer -- the entry for a name is one
// address for the whole program, whichever module wrote it.
//
// Written from the map, which is by name, so the entries come out in the
// order they were given and not in the order the names sort
// Record 0057. Three operators of the language have no C++ operator behind
// them, and these are what the emitter calls instead. Only the ones a program
// reached are written: a program with no '**' and no '//' carries none of
// this, which is also what keeps a golden that has neither byte for byte the
// same as it was.
//
// '<cmath>' is included here rather than at the top for the same reason -- an
// include at file scope is an include wherever it is written, and the head of
// the file stays the three every program has
std::string Emitter::emit_arithmetic_helpers() {
    std::string out;

    if (needs_floor_division_floating) {
        out += "#include <cmath>\n\n";
    }

    if (needs_power_signed) {
        out += "// record 0057: 'a ** b' over a signed whole number. C++ has "
               "no operator\n"
               "// for it. A negative exponent is 1/(a ** -b) truncated "
               "toward zero, which\n"
               "// is 0 for every base but 1 and -1\n"
               "static int64_t __power_i(int64_t base, int64_t exponent) {\n"
               "    if (exponent < 0) {\n"
               "        if (base == 1) {\n"
               "            return 1;\n"
               "        }\n"
               "\n"
               "        if (base == -1) {\n"
               "            return exponent % 2 == 0 ? 1 : -1;\n"
               "        }\n"
               "\n"
               "        return 0;\n"
               "    }\n"
               "\n"
               "    int64_t answer = 1;\n"
               "\n"
               "    for (int64_t i = 0; i < exponent; i++) {\n"
               "        answer = (int64_t) ((uint64_t) answer * (uint64_t) base);\n"
               "    }\n"
               "\n"
               "    return answer;\n"
               "}\n\n";
    }

    if (needs_power_unsigned) {
        out += "// the same, where neither side can be negative\n"
               "static uint64_t __power_u(uint64_t base, uint64_t exponent) "
               "{\n"
               "    uint64_t answer = 1;\n"
               "\n"
               "    for (uint64_t i = 0; i < exponent; i++) {\n"
               "        answer *= base;\n"
               "    }\n"
               "\n"
               "    return answer;\n"
               "}\n\n";
    }

    // the support package's, in Haard, so the three paths give the same
    // bits (record 0084)
    if (needs_power_floating) {
        out += "// and over a float, where the exponent need not be whole\n"
               "static double __power_f(double base, double exponent) {\n"
               "    return " + support_function("__pow")
             + "(base, exponent);\n"
               "}\n\n";
    }

    out += emit_checked_helpers();

    if (needs_floor_division_floating) {
        out += "// the same over a float, which is the floor of the "
               "quotient\n"
               "static double __floor_div_f(double a, double b) {\n"
               "    return std::floor(a / b);\n"
               "}\n\n";
    }

    // the compound forms, after the helpers they call
    for (const std::pair<const std::string, std::string>& helper :
         compound_helpers) {
        out += helper.second;
    }

    return out;
}

// Record 0083. The arithmetic C++ leaves undefined and Haard does not, written
// only when a program reached it, and everything that stops the program goes
// through one function, so what was printed has gone out first
std::string Emitter::emit_checked_helpers() {
    std::string out;
    bool stops = needs_float_fit || needs_index;

    for (const char* one : {"__div_i", "__div_u", "__rem_i", "__rem_u",
                            "__floor_div_i"}) {
        stops = stops || reached_helpers.count(one) > 0;
    }

    if (stops) {
        needs_abort = true;
        out += "[[noreturn]] static void __abort_with(const char* message) {\n"
               "    fflush(stdout);\n"
               "    fprintf(stderr, \"%s\\n\", message);\n"
               "    fflush(stderr);\n"
               "    abort();\n"
               "}\n\n";
    }

    if (needs_index) {
        out += "// answer 9: every index of a fixed array, and what a container's "
               "own\n// operator[] asks. A negative one is a very large one\n"
               "static int64_t __index(int64_t index, int64_t length) {\n"
               "    if ((uint64_t) index >= (uint64_t) length) {\n"
               "        char message[80];\n\n"
               "        snprintf(message, sizeof message, \"index %lld out of "
               "range for length %lld\",\n"
               "                 (long long) index, (long long) length);\n"
               "        __abort_with(message);\n"
               "    }\n\n"
               "    return index;\n"
               "}\n\n";
    }

    if (needs_float_fit) {
        out += "// Hadley 2026-10-20: a float fits when its whole part does, "
               "and a NaN does not\n"
               "static double __float_fits(double real, double low, double high) "
               "{\n"
               "    if (!(real > low - 1.0 && real < high)) {\n"
               "        __abort_with(\"a float that does not fit in the whole "
               "number\");\n"
               "    }\n\n"
               "    return real;\n"
               "}\n\n";
    }

    if (reached_helpers.count("__div_i")) {
        out += "// answer 3: a zero divisor stops the program, and MIN / -1 is "
               "MIN\n"
               "static int64_t __div_i(int64_t a, int64_t b) {\n"
               "    if (b == 0) {\n"
               "        __abort_with(\"division by zero\");\n"
               "    }\n\n"
               "    return b == -1 ? (int64_t) (0 - (uint64_t) a) : a / b;\n"
               "}\n\n";
    }

    if (reached_helpers.count("__rem_i")) {
        out += "static int64_t __rem_i(int64_t a, int64_t b) {\n"
               "    if (b == 0) {\n"
               "        __abort_with(\"division by zero\");\n"
               "    }\n\n"
               "    return b == -1 ? 0 : a % b;\n"
               "}\n\n";
    }

    if (reached_helpers.count("__div_u")) {
        out += "static uint64_t __div_u(uint64_t a, uint64_t b) {\n"
               "    if (b == 0) {\n"
               "        __abort_with(\"division by zero\");\n"
               "    }\n\n"
               "    return a / b;\n"
               "}\n\n";
    }

    if (reached_helpers.count("__rem_u")) {
        out += "static uint64_t __rem_u(uint64_t a, uint64_t b) {\n"
               "    if (b == 0) {\n"
               "        __abort_with(\"division by zero\");\n"
               "    }\n\n"
               "    return a % b;\n"
               "}\n\n";
    }

    if (reached_helpers.count("__floor_div_i")) {
        out += "// record 0057: 'a // b' FLOORS, where C++'s '/' truncates toward "
               "zero.\n"
               "// The two differ exactly when the signs differ and the division "
               "is not exact\n"
               "static int64_t __floor_div_i(int64_t a, int64_t b) {\n"
               "    if (b == 0) {\n"
               "        __abort_with(\"division by zero\");\n"
               "    }\n\n"
               "    if (b == -1) {\n"
               "        return (int64_t) (0 - (uint64_t) a);\n"
               "    }\n\n"
               "    int64_t answer = a / b;\n"
               "\n"
               "    if (a % b != 0 && ((a < 0) != (b < 0))) {\n"
               "        answer--;\n"
               "    }\n"
               "\n"
               "    return answer;\n"
               "}\n\n";
    }

    if (reached_helpers.count("__shl")) {
        out += "// answer 2: a count at or past the width gives the arithmetic "
               "result, and a\n// negative one counts as too large. Casting "
               "back cuts what passed the width\n"
               "static uint64_t __shl(uint64_t value, int64_t count) {\n"
               "    return count < 0 || count >= 64 ? 0 : value << count;\n"
               "}\n\n";
    }

    if (reached_helpers.count("__shr_i")) {
        out += "static int64_t __shr_i(int64_t value, int64_t count) {\n"
               "    return value >> (count < 0 || count >= 64 ? 63 : count);\n"
               "}\n\n";
    }

    if (reached_helpers.count("__shr_u")) {
        out += "static uint64_t __shr_u(uint64_t value, int64_t count) {\n"
               "    return count < 0 || count >= 64 ? 0 : value >> count;\n"
               "}\n\n";
    }

    return out;
}

// 'x //= b', 'x /= b', 'x %= b' and the three shifts. The operators behind them
// are calls, so the compound form cannot be C++'s own -- and 'x = f(x, b)' would
// evaluate the place twice, which 'xs[next()] //= 2' would notice. So the place
// is handed over by its address, once, to a helper written per type that does
// the operation and the store
void Emitter::emit_compound(u32 module, u32 node, const std::string& oper) {
    if (emit_operator(module, node)) {
        return;
    }

    // an assignment is typed by what it writes: the place on its left
    u32 place = child_of(module, node, 0);
    u32 right = child_of(module, node, 1);
    u32 which = builtin_of(module, place);
    bool shift = oper == "<<" || oper == ">>" || oper == ">>>";
    bool floating = which == BUILTIN_F32 || which == BUILTIN_F64;
    bool whole = which != BUILTIN_COUNT
                 && is_a_whole_number((BuiltinType) which);

    // what C++'s own form already means: a float's '/', '%' on whatever else
    // reached here, and a written divisor, which is not zero and not -1
    bool has_a_helper = whole || (which == BUILTIN_CHAR && !shift)
                        || (floating && oper == "//");

    if (!has_a_helper) {
        // C++ has no such operator, and '//=' would open a comment
        if (oper == "//" || oper == ">>>") {
            fail("'" + oper + "=' is not defined on this type");
            return;
        }

        emit_binary(module, node, oper + "=");
        return;
    }

    if ((oper == "/" || oper == "%")
        && kind_of(module, right) == AST_INTEGER_LITERAL) {
        emit_binary(module, node, oper + "=");
        return;
    }

    std::string own = type_name(module, types_value(module, place));
    std::string call;

    if (floating) {
        needs_floor_division_floating = true;
        call = "__floor_div_f(*place, by)";
    } else if (oper == ">>>" && is_signed((BuiltinType) which)) {
        call = arithmetic_helper(which, oper) + "((" + unsigned_twin(which)
               + ")*place, by)";
    } else {
        call = arithmetic_helper(which, oper) + "(*place, by)";
    }

    std::string name = oper == "//"   ? "floor_div"
                       : oper == "/"  ? "div"
                       : oper == "%"  ? "rem"
                       : oper == "<<" ? "shl"
                       : oper == ">>" ? "shr"
                                      : "ushr";
    std::string helper = "__assign_" + name + "_" + own;

    if (compound_helpers.count(helper) == 0) {
        compound_helpers[helper] =
            "static " + own + " " + helper + "(" + own + "* place, " + own
            + " by) {\n    *place = (" + own + ")" + call
            + ";\n    return *place;\n}\n\n";
    }

    out << helper << "(&";
    emit_operand(module, place, 3);
    out << ", ";
    emit_expression(module, right);
    out << ")";
}

std::string Emitter::emit_symbol_table() {
    if (symbols.size() == 0) {
        return "";
    }

    std::vector<std::string> names(symbols.size());

    for (const std::pair<const std::string, u32>& entry : symbols) {
        names[entry.second] = entry.first;
    }

    std::string table = "// record 0041: one entry per symbol, and every "
                        "':name' is a pointer to one\n";

    table += "static const char* const __symbols[] = {\n";

    for (const std::string& name : names) {
        table += "    \"";

        // the name as C++ reads it. A symbol written with ' may hold a bare "
        // and that one has to be escaped; an escape already in it meant
        // something where it was written and means the same here
        table += cpp_escapes(name, '"');
        table += "\",\n";
    }

    return table + "};\n\n";
}

// Record 0037. A string literal that reached a written class type is a
// **construction the typer chose**, and it wrote the 'init' it means down on
// the literal. So the emitter does not work a conversion out from two types:
// it writes the call, and a class that has no such constructor was reported
// where the literal was written rather than by g++ afterwards.
//
// Only a literal, which is the record's rule: an identifier carries a
// recorded declaration too, and it is the thing it names and not a
// construction of it
// Record 0045's other shape, and the one the source WRITES: a call whose
// callee names a type. What says so is the type of the call node itself --
// an ordinary call is typed by the return of what it called, and this one is
// typed as the thing it builds, which is the callee.
//
// Told apart by the callee, because that is what the record is about. A name
// that is a type is one of three nodes and never a '.' or a '->': record
// 0043's 'Action.Click(1, 2)' is a variant, and it keeps the path it had
bool Emitter::is_a_constructing_call(u32 module_index, u32 node) {
    if (node == 0 || kind_of(module_index, node) != AST_CALL) {
        return false;
    }

    u32 callee = child_of(module_index, node, 0);
    AstNodeKind kind = kind_of(module_index, callee);

    if (kind == AST_BUILTIN_TYPE) {
        return true;
    }

    if (kind != AST_IDENTIFIER && kind != AST_SCOPE
        && kind != AST_GENERIC_NAME) {
        return false;
    }

    Module* module = compilation->get_module(module_index);
    u32 made = type_at(module_index, node);

    if (made == INVALID_TYPE) {
        return false;
    }

    // the callee names a type when what the CALLEE resolved to is the same
    // declaration the call was typed as. A function giving back one of these
    // resolved to the function instead, which is the ordinary call
    Type* entry = module->get_types()->get_type(made);
    Resolution* named = module->get_resolutions()->get(
        kind == AST_GENERIC_NAME ? child_of(module_index, callee, 0) : callee);

    return entry->kind == TYPE_NAMED && named->candidate == 0;
}

bool Emitter::is_a_construction(u32 module_index, u32 node) {
    if (node == 0 || kind_of(module_index, node) != AST_STRING_LITERAL) {
        return false;
    }

    return compilation->get_module(module_index)->get_resolutions()
               ->get(node)->candidate != 0;
}

// '<Class>(<the literal>)', which is the only spelling C++ has for naming a
// constructor -- what makes it a call this compiler can see is that the
// choice was already made, and not left for C++ to find one of its own
bool Emitter::emit_construction(u32 module_index, u32 node) {
    if (!is_a_construction(module_index, node)) {
        return false;
    }

    Module* module = compilation->get_module(module_index);
    u32 type = type_at(module_index, node);
    Type* entry = module->get_types()->get_type(module->get_types()
                                                    ->value_of(type));

    if (entry->kind != TYPE_NAMED) {
        return false;
    }

    out << name_of(entry->module, entry->subject) << "(";
    emit_expression(module_index, node);
    out << ")";

    return true;
}

bool Emitter::emit_conversion(u32 module_index, u32 holder, u32 wanted,
                              u32 node) {
    u32 given = type_at(module_index, node);

    if (wanted == INVALID_TYPE || given == INVALID_TYPE) {
        return false;
    }

    if (emit_moved(module_index, holder, wanted, node)) {
        return true;
    }

    // '&&x' where a plain reference is asked for: the move falls back to
    // what it names (record 0018's entry, 2026-09-30), and C++ will not bind
    // a 'T&&' to a 'T&' -- so what is written is the place itself
    if (kind_of(module_index, node) == AST_MOVE
        && compilation->get_module(holder)->get_types()->get_type(wanted)->kind
               == TYPE_REFERENCE) {
        emit_expression(module_index, child_of(module_index, node, 0));
        return true;
    }

    // 'wanted' is a parameter's type and belongs to the table of the module
    // that DECLARED the function, while 'given' belongs to this one. Record
    // 0016: an index does not cross a module boundary, and reading one in the
    // wrong table is the bug this project has now made four times -- here it
    // turned '__io_open_read(path)' into '__io_open_read(File(path))'
    TypeTable* there = compilation->get_module(holder)->get_types();
    TypeTable* here = compilation->get_module(module_index)->get_types();
    Type* entry = there->get_type(there->value_of(wanted));

    if (entry->kind != TYPE_NAMED) {
        return false;
    }

    // Record 0037's construction, which by now types as the class it builds
    // -- so the branches below would call it 'the same class' and write
    // nothing at all, and C++ would be back to finding the conversion itself
    if (is_a_construction(module_index, node)) {
        bool into = there->get_type(wanted)->kind == TYPE_REFERENCE;
        std::string held = name_of(entry->module, entry->subject);

        // a temporary is an rvalue, and C++ will not bind one to a plain
        // reference
        if (into) {
            out << "const_cast<" << held << "&>(static_cast<const " << held
                << "&>(";
        }

        emit_construction(module_index, node);

        if (into) {
            out << "))";
        }

        return true;
    }

    // and the same class is the same **pair**, which record 0016 does write
    // down, rather than the same index, which it does not
    Type* from = here->get_type(here->value_of(given));
    bool same = from->kind == TYPE_NAMED && from->module == entry->module
             && from->subject == entry->subject;

    // Already the right class, so nothing is converted -- but an rvalue still
    // will not bind to C++'s plain reference, and a call gives back one. That
    // was broken before any of this and had simply never been written:
    // 'append(gives())' where 'gives' returns a String by value
    if (same) {
        if (there->get_type(wanted)->kind != TYPE_REFERENCE
            || !is_an_rvalue(module_index, node)) {
            return false;
        }

        std::string held = name_of(entry->module, entry->subject);

        out << "const_cast<" << held << "&>(static_cast<const " << held
            << "&>(";
        emit_expression(module_index, node);
        out << "))";

        return true;
    }

    // A derived class given to a reference of its base IS the object, which
    // C++ binds as it is (record 0035: a reference is the thing it names).
    // Until 2026-11-03 this fell to the construction below and wrote
    // 'Base(d)', a sliced temporary, so a virtual call through the reference
    // ran the base's method -- found by the IR, which bound it
    if (there->get_type(wanted)->kind == TYPE_REFERENCE && from->kind == TYPE_NAMED) {
        u32 at_module = from->module;
        u32 at_subject = from->subject;

        while (true) {
            Module* owning = compilation->get_module(at_module);
            u32 base = owning->get_symbols()->get_candidate(at_subject)->super;

            if (base == INVALID_TYPE || base == 0) {
                break;
            }

            Type* above = owning->get_types()->get_type(base);

            if (above->kind != TYPE_NAMED) {
                break;
            }

            if (above->module == entry->module && above->subject == entry->subject) {
                return false;
            }

            at_module = above->module;
            at_subject = above->subject;
        }
    }

    std::string name = name_of(entry->module, entry->subject);

    // a temporary is an rvalue and C++ will not bind one to a plain reference
    bool reference = there->get_type(wanted)->kind == TYPE_REFERENCE;

    if (reference) {
        out << "const_cast<" << name << "&>(static_cast<const " << name
            << "&>(";
    }

    out << name << "(";
    emit_expression(module_index, node);
    out << ")";

    if (reference) {
        out << "))";
    }

    return true;
}

// whether this expression gives back a value with no name, which is the one
// thing C++ will not bind to a plain reference. A call is the shape that
// matters; a name, a member and an index all name something
bool Emitter::is_an_rvalue(u32 module_index, u32 node) {
    switch (kind_of(module_index, node)) {
    case AST_CALL:

    // a literal is one too, and an EMPTY one is the only literal that reaches
    // here: every other is hoisted into a binding and arrives as a name
    case AST_LIST:
    case AST_ARRAY:

    // Record 0052: a range written as a value is one too, and it is not
    // hoisted -- it is a construction the emitter writes in place, so it
    // arrives here as itself. Without this 'Array<i32>(2..6)' handed a
    // temporary to a 'Range&' and g++ refused it
    case AST_INCLUSIVE_RANGE:
    case AST_EXCLUSIVE_RANGE:
        return true;

    case AST_PARENTHESIS:
        return is_an_rvalue(module_index, child_of(module_index, node, 0));

    default:
        break;
    }

    return false;
}

u32 Emitter::called_candidate(u32 module_index, u32 call, u32& holder) {
    Module* module = compilation->get_module(module_index);
    u32 at = child_of(module_index, call, 0);

    while (true) {
        AstNodeKind kind = kind_of(module_index, at);

        if (kind == AST_DOT || kind == AST_ARROW) {
            at = child_of(module_index, at, 1);
            continue;
        }

        if (kind == AST_PARENTHESIS) {
            at = child_of(module_index, at, 0);
            continue;
        }

        // Record 0054: 'f<i32>(3)' hangs the name under an AST_GENERIC_NAME,
        // and the resolution is written on the **name** -- the type phase
        // unwraps it the same way to find where to point
        if (kind == AST_GENERIC_NAME) {
            at = child_of(module_index, at, 0);
            continue;
        }

        break;
    }

    Resolution* found = module->get_resolutions()->get(at);

    holder = found->module;

    return found->candidate;
}

u32 Emitter::raw_parameter_of(u32 module_index, u32 candidate, u32 which) {
    Module* module = compilation->get_module(module_index);
    u32 signature = module->get_symbols()->get_candidate(candidate)->type;

    if (signature == INVALID_TYPE) {
        return INVALID_TYPE;
    }

    Type* entry = module->get_types()->get_type(signature);

    return which + 1 >= entry->argument_count
               ? INVALID_TYPE
               : module->get_types()->get_argument(entry->first_argument
                                                   + which);
}

u32 Emitter::parameters_of(u32 module_index, u32 candidate) {
    Module* module = compilation->get_module(module_index);
    u32 signature = module->get_symbols()->get_candidate(candidate)->type;

    if (signature == INVALID_TYPE) {
        return 0;
    }

    u32 held = module->get_types()->get_type(signature)->argument_count;

    return held > 0 ? held - 1 : 0;
}

// and the type of one of them, with any reference read through: what is
// declared is the value, and record 0035 makes a reference the thing it names
u32 Emitter::parameter_of(u32 module_index, u32 candidate, u32 which) {
    Module* module = compilation->get_module(module_index);
    TypeTable* types = module->get_types();
    u32 signature = module->get_symbols()->get_candidate(candidate)->type;
    Type* entry = types->get_type(signature);

    return types->value_of(types->get_argument(entry->first_argument + which));
}

// whether this class declares a method of this name taking two parameters.
// Enough for the one question asked of it and no more: what an array literal
// needs is the shape and not the exact types, which record 0002 has already
// made concrete by the time this runs
bool Emitter::takes_two(u32 module_index, u32 candidate,
                        const std::string& name) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    u32 declaration = module->get_symbols()->get_candidate(candidate)->ast_node;

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) == AST_FUNCTION
            && query.get_declaration_name(member) == name
            && query.get_params(member).size() == 2) {
            return true;
        }
    }

    return false;
}

bool Emitter::emit_copy_assignment(u32 module_index, u32 node) {
    u32 left = child_of(module_index, node, 0);

    // 'y = &&x', Hadley 2026-09-30: the mirror of record 0031's assignment,
    // which destroys and then copies -- this destroys and then moves, by the
    // class's move 'init'. Asked first, since a class that can only be moved
    // declares no copy, and C++'s own '=' would copy the pointer it owns
    if (emit_move_assignment(module_index, node)) {
        return true;
    }

    if (!declares_copy(module_index, type_at(module_index, left))) {
        return false;
    }

    u32 right = child_of(module_index, node, 1);
    TypeTable* types = compilation->get_module(module_index)->get_types();

    // Record 0031's assignment takes a **reference**, so what the right side
    // has to become is a reference to the left's class -- and asking for it
    // that way is what makes the one helper below enough.
    //
    // It is the same helper an argument goes through, and it answers both
    // questions at once: a right side of another type is BUILT into one, and
    // a value with no name is given one to bind to. 'a = []' and 'a =
    // gives()' are the second; 's = "abc"' is the first, and until 2026-09-08
    // it was neither -- the emitter handed a 'char*' straight to a method
    // taking a 'String&', which Haard accepted (record 0018's list says a
    // char* fits a String) and **C++ refused**. It compiled here and failed
    // there, which is the failure record 0037 exists to prevent
    u32 wanted = types->reference(types->value_of(type_at(module_index, left)));

    emit_operand(module_index, left, 2);
    out << (is_pointer(module_index, left) ? "->" : ".") << "m_assign(";

    if (!emit_conversion(module_index, module_index, wanted, right)) {
        emit_expression(module_index, right);
    }

    out << ")";

    return true;
}

bool Emitter::emit_move_assignment(u32 module_index, u32 node) {
    u32 left = child_of(module_index, node, 0);
    u32 right = child_of(module_index, node, 1);
    TypeTable* types = compilation->get_module(module_index)->get_types();
    u32 given = type_at(module_index, right);

    if (given == INVALID_TYPE
        || types->get_type(given)->kind != TYPE_MOVE_REFERENCE) {
        return false;
    }

    u32 target = types->value_of(type_at(module_index, left));
    Type* entry = types->get_type(target);

    // a tuple's 'm_move_assign' takes the place, as its '__move' does
    if (entry->kind == TYPE_TUPLE && tuple_moves(module_index, target)) {
        emit_operand(module_index, left, 2);
        out << ".m_move_assign(";
        emit_expression(module_index, kind_of(module_index, right) == AST_MOVE
                                          ? child_of(module_index, right, 0)
                                          : right);
        out << ")";

        return true;
    }

    if (entry->kind != TYPE_NAMED) {
        return false;
    }

    u32 declaration = compilation->get_module(entry->module)->get_symbols()
                          ->get_candidate(entry->subject)->ast_node;

    if (move_init_of(entry->module, declaration) == 0) {
        return false;
    }

    emit_operand(module_index, left, 2);
    out << (is_pointer(module_index, left) ? "->" : ".") << "m_move_assign(";
    emit_expression(module_index, right);
    out << ")";

    return true;
}

bool Emitter::declares_copy(u32 module_index, u32 type) {
    if (type == INVALID_TYPE) {
        return false;
    }

    // Through a reference, record 0035's rule: 'xs[i] = s' assigns to the
    // String the 'String&' names, and asking about the reference itself made
    // it a C++ '=' -- which copies the pointer. Found by the bootstrap's
    // Logger, sorting an 'Array<Log>' in place
    TypeTable* types = compilation->get_module(module_index)->get_types();
    Type* entry = types->get_type(types->value_of(type));

    // Record 0067: a tuple is assigned element by element when one of them
    // asks for it -- or when one is a reference, which C++'s implicit '='
    // will not assign at all and record 0035 assigns THROUGH
    if (entry->kind == TYPE_TUPLE) {
        for (u32 one : types->get_arguments(types->value_of(type))) {
            if (types->get_type(one)->kind == TYPE_REFERENCE
                || declares_copy(module_index, one)) {
                return true;
            }
        }

        return false;
    }

    if (entry->kind != TYPE_NAMED) {
        return false;
    }

    Module* holder = compilation->get_module(entry->module);
    AstQuery query;

    query.set_module(holder);

    u32 declaration =
        holder->get_symbols()->get_candidate(entry->subject)->ast_node;

    // an enum whose union holds a class writes its own 'm_assign', for the
    // same reason a class that owns something does: what is there has to be
    // destroyed before what is coming is built
    if (kind_of(entry->module, declaration) == AST_ENUM) {
        return holds_a_class(entry->module, declaration);
    }

    return copy_init_of(entry->module, declaration) != 0
        || assigns_by_field(entry->module, declaration);
}

// Record 0031 made an assignment between two values of a class that owns
// something a call to 'm_assign', and record 0034 keeps C++'s 'operator=' out
// of the emitted program. Together they left a hole one level down: a class
// that owns nothing itself but HOLDS a field that does -- a 'Log' with a
// 'String' message -- was assigned by C++'s implicit 'operator=', member by
// member, and C++ assigned the String member by ITS implicit 'operator=',
// which copies the pointer. Two owners of one buffer, freed twice, in silence:
// found by the bootstrap's scanner, whose 'Array<Log>' did exactly that.
//
// So such a class is assigned the way C++ would have done it had the member
// been right: field by field, each by its own rule -- 'm_assign' for one that
// has it, '=' for one that does not. The base is a field for this purpose.
// Its copy CONSTRUCTOR needs nothing: C++'s implicit one copies each member
// by its copy constructor, and the owning class writes a deep one
bool Emitter::assigns_by_field(u32 module_index, u32 declaration) {
    if (kind_of(module_index, declaration) == AST_ENUM
        || copy_init_of(module_index, declaration) != 0) {
        return false;
    }

    Module* module = compilation->get_module(module_index);
    u32 candidate = module->get_symbols()->candidate_of(declaration);
    AstQuery query;

    if (candidate == 0) {
        return false;
    }

    u32 base = module->get_symbols()->get_candidate(candidate)->super;

    if (base != INVALID_TYPE && declares_copy(module_index, base)) {
        return true;
    }

    query.set_module(module);

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) == AST_FIELD
            && declares_copy(module_index, declared_type(module_index, member))) {
            return true;
        }
    }

    return false;
}

void Emitter::emit_assignment_by_field(u32 module_index, u32 declaration,
                                       const std::string& holder) {
    Module* module = compilation->get_module(module_index);
    u32 candidate = module->get_symbols()->candidate_of(declaration);
    u32 base = module->get_symbols()->get_candidate(candidate)->super;
    AstQuery query;

    query.set_module(module);

    out << "void " << holder << "::m_assign(" << holder << "& other) {\n"
        << "    if (this == &other) {\n        return;\n    }\n\n";

    if (base != INVALID_TYPE) {
        Type* entry = module->get_types()->get_type(base);
        std::string above = name_of(entry->module, entry->subject);

        if (declares_copy(module_index, base)) {
            out << "    this->" << above << "::m_assign(other);\n";
        } else {
            out << "    static_cast<" << above << "&>(*this) = other;\n";
        }
    }

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) != AST_FIELD) {
            continue;
        }

        u32 field = module->get_symbols()->candidate_of(member);

        if (field == 0) {
            continue;
        }

        std::string name = name_of(module_index, field);

        if (declares_copy(module_index, declared_type(module_index, member))) {
            out << "    this->" << name << ".m_assign(other." << name
                << ");\n";
        } else {
            out << "    this->" << name << " = other." << name << ";\n";
        }
    }

    out << "}\n\n";
}

bool Emitter::is_constant_literal(u32 module_index, u32 node) {
    switch (kind_of(module_index, node)) {
    case AST_INTEGER_LITERAL:
    case AST_FLOAT_LITERAL:
    case AST_CHAR_LITERAL:
    case AST_STRING_LITERAL:
    case AST_TRUE:
    case AST_FALSE:
        return true;

    default:
        break;
    }

    return false;
}

u32 Emitter::copy_init_of(u32 module_index, u32 declaration) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    AstQuery query;

    query.set_module(module);

    u32 own = table->candidate_of(declaration);

    if (own == 0) {
        return 0;
    }

    u32 mine = module->get_types()->named(module_index, own,
                                          std::vector<u32>());

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) != AST_FUNCTION
            || query.get_declaration_name(member) != "init") {
            continue;
        }

        u32 candidate = table->candidate_of(member);

        if (candidate == 0 || parameters_of(module_index, candidate) != 1) {
            continue;
        }

        u32 raw = raw_parameter_of(module_index, candidate, 0);

        // a 'T&&' is read through by 'value_of' too, and that one is the
        // MOVE 'init' and not the copy (Hadley, 2026-09-30)
        if (raw != INVALID_TYPE && module->get_types()->get_type(raw)->kind
                                       == TYPE_MOVE_REFERENCE) {
            continue;
        }

        if (module->get_types()->value_of(raw) == mine) {
            return candidate;
        }
    }

    return 0;
}

u32 Emitter::member_named(u32 module_index, u32 declaration,
                          const std::string& name) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;
    u32 found = 0;

    query.set_module(module);

    for (u32 member : query.get_members(declaration)) {
        if (kind_of(module_index, member) == AST_FUNCTION
            && query.get_declaration_name(member) == name) {
            found = module->get_symbols()->candidate_of(member);
        }
    }

    return found;
}

std::string Emitter::declare(u32 module_index, u32 type,
                             const std::string& name) {
    std::string tail = name.size() > 0 ? " " + name : "";

    if (type == INVALID_TYPE) {
        fail("a type that was never built");
        return "void" + tail;
    }

    Module* module = compilation->get_module(module_index);
    TypeTable* types = module->get_types();
    Type* entry = types->get_type(type);
    u32 inside = entry->argument_count > 0
                     ? types->get_argument(entry->first_argument)
                     : INVALID_TYPE;

    switch ((TypeKind) entry->kind) {
    case TYPE_BUILTIN:
        return std::string(entry->subject < BUILTIN_COUNT
                               ? BUILTIN_CPP[entry->subject]
                               : "void") + tail;

    case TYPE_NAMED:
        return name_of(entry->module, entry->subject) + tail;

    case TYPE_POINTER:
        return declare(module_index, inside, "*" + name);

    case TYPE_REFERENCE:
        return declare(module_index, inside, "&" + name);

    case TYPE_MOVE_REFERENCE:
        return declare(module_index, inside, "&&" + name);

    case TYPE_FUNCTION:
        return function_type_name(module_index, type) + tail;

    case TYPE_TUPLE:
        return tuple_type_name(module_index, type) + tail;

    case TYPE_ARRAY:
        if (entry->subject == NO_LENGTH) {
            fail("an array with no length cannot be emitted yet");
            return "void" + tail;
        }

        return declare(module_index, inside,
                       name + "[" + std::to_string(entry->subject) + "]");

    default:
        break;
    }

    fail("this type cannot be emitted yet");

    return "void" + tail;
}

u32 Emitter::holder_of(u32 module_index, u32 candidate) {
    Module* module = compilation->get_module(module_index);
    SymbolTable* table = module->get_symbols();
    u32 inside = table->scope_owned_by(
        table->get_candidate(candidate)->ast_node);

    if (inside == 0) {
        return 0;
    }

    u32 around = table->get_scope(inside)->parent;

    return around == 0 ? 0 : table->get_scope(around)->owner;
}

bool Emitter::is_pointer(u32 module, u32 node) {
    u32 type = type_at(module, node);

    if (type == INVALID_TYPE) {
        return false;
    }

    // a 'T*&' is a pointer too, read through the reference
    TypeTable* types = compilation->get_module(module)->get_types();

    return types->get_type(types->value_of(type))->kind == TYPE_POINTER;
}

u32 Emitter::type_at(u32 module, u32 node) {
    return compilation->get_module(module)->get_resolutions()->get(node)->type;
}

// The type a **declaration** was given, which is not the same table: the
// ResolutionTable is indexed by node and holds what an *expression* turned out
// to be, while a field, a parameter and a binding carry theirs on the
// candidate the collector filled
u32 Emitter::declared_type(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);
    u32 candidate = module->get_symbols()->candidate_of(node);

    return candidate == 0
               ? INVALID_TYPE
               : module->get_symbols()->get_candidate(candidate)->type;
}

AstNodeKind Emitter::kind_of(u32 module, u32 node) {
    return (AstNodeKind) compilation->get_module(module)->get_ast()
        ->get_node(node)->get_kind();
}

u32 Emitter::child_of(u32 module_index, u32 node, u32 which) {
    Ast* ast = compilation->get_module(module_index)->get_ast();
    u32 child = ast->get_node(node)->get_children();

    while (child != 0 && which > 0) {
        child = ast->get_node(child)->get_sibling();
        which--;
    }

    return child;
}

std::string Emitter::text_of(u32 module_index, u32 node) {
    Module* module = compilation->get_module(module_index);

    return std::string(module->get_token_value(
        module->get_ast()->get_node(node)->get_token()));
}

void Emitter::line(const std::string& text) {
    out << std::string(indentation * 4, ' ') << text << '\n';
}

bool Emitter::is_a_tuple(u32 module_index, u32 node) {
    u32 type = type_at(module_index, node);

    if (type == INVALID_TYPE) {
        return false;
    }

    TypeTable* types = compilation->get_module(module_index)->get_types();

    return types->get_type(types->value_of(type))->kind == TYPE_TUPLE;
}

// the number a tuple's subscript writes, which the typer has already said is
// a literal inside the tuple
u32 Emitter::position_of(u32 module_index, u32 node) {
    u64 value = 0;

    integer_value(text_of(module_index, node), value);

    return (u32) value;
}
