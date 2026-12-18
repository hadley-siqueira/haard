#include <haard/lowering/ir_lowerer.h>

#include <haard/ir/ir_flattener.h>
#include <haard/ir/ir_verifier.h>
#include <haard/lowering/function_lowerer.h>

using namespace haard;

IrLowerer::IrLowerer() {
    compilation = nullptr;
    target = nullptr;
    program = nullptr;
    alloc_native.index = 0;
    free_native.index = 0;
    entry_of_list.index = 0;
    entry_taking = 0;
    next_body = 0;
    next_structor = 0;
    next_closure = 0;
    next_adapter = 0;
}

void IrLowerer::set_compilation(Compilation* compilation) {
    this->compilation = compilation;
    type_builder.set_compilation(compilation);
}

void IrLowerer::set_target(const Target* target) {
    this->target = target;
}

void IrLowerer::set_program(IrProgram* program) {
    this->program = program;
}

bool IrLowerer::lower() {
    error.clear();
    translator.set_compilation(compilation);
    translator.set_target(target);
    translator.set_types(program->get_types());

    // every class translated before the vtables are worked out
    if (!translator.translate_program()) {
        fail("not lowered yet: " + translator.get_error());
        return false;
    }

    program->get_classes()->set_compilation(compilation);
    program->get_classes()->build();

    // Question 89: only what is reachable goes in. The roots are 'main' and
    // every global's value; a function is declared when something asks for
    // it, and its body lowered after, which may ask for more
    return declare_main() && declare_runtime() && declare_globals()
        && lower_globals() && lower_entry() && drain() && verify("lowering");
}

bool IrLowerer::finish() {
    IrFlattener flattener;

    flattener.set_program(program);

    for (u32 i = 1; i < program->get_object_count(); i++) {
        IrObject& object = program->get_object({i});

        if (object.kind == IR_OBJECT_FUNCTION && !object.native) {
            flattener.flatten({i});
        }
    }

    return verify("flatten");
}

const std::string& IrLowerer::get_error() {
    return error;
}

Compilation* IrLowerer::get_compilation() {
    return compilation;
}

IrTypeTranslator* IrLowerer::get_translator() {
    return &translator;
}

const Target* IrLowerer::get_target() {
    return target;
}

IrObjectId IrLowerer::global_of(u32 module, u32 candidate) {
    std::map<std::pair<u32, u32>, u32>::iterator found =
        globals.find(std::make_pair(module, candidate));
    IrObjectId id = {found == globals.end() ? 0 : found->second};

    return id;
}

IrObjectId IrLowerer::global_temporary(IrTypeId type) {
    return program->add_zeroed(unique("temporary"), type);
}

IrObjectId IrLowerer::text(const std::string& bytes) {
    std::map<std::string, u32>::iterator found = texts.find(bytes);

    if (found != texts.end()) {
        return {found->second};
    }

    IrObjectId made =
        program->add_text("text." + std::to_string(texts.size()), bytes);

    texts[bytes] = made.index;

    return made;
}

IrObjectId IrLowerer::symbol(const std::string& name) {
    std::map<std::string, u32>::iterator found = symbols.find(name);

    if (found != symbols.end()) {
        return {found->second};
    }

    IrObjectId made = program->add_text(
        "symbol." + std::to_string(symbols.size()), name);

    symbols[name] = made.index;

    return made;
}

IrObjectId IrLowerer::allocator() {
    if (alloc_native.index == 0) {
        IrTypeTable* types = program->get_types();

        alloc_native = program->add_native(
            "__alloc",
            program->signature({types->integer(target->pointer_size)},
                               types->pointer(IR_SPACE_GENERIC)));
    }

    return alloc_native;
}

IrObjectId IrLowerer::deallocator() {
    if (free_native.index == 0) {
        free_native = program->add_native(
            "__free",
            program->signature(
                {program->get_types()->pointer(IR_SPACE_GENERIC)}, {0}));
    }

    return free_native;
}

IrObjectId IrLowerer::power_of_floats() {
    u32 support = compilation->get_support_module();
    Module* module = compilation->get_module(support);
    AstQuery query;

    query.set_module(module);

    for (u32 function : query.get_functions()) {
        if (query.get_declaration_name(function) == "__pow") {
            return function_of(support,
                               module->get_symbols()->candidate_of(function));
        }
    }

    fail("the support package has no '__pow'");
    return {0};
}

IrObjectId IrLowerer::function_of(u32 module, u32 candidate) {
    std::map<std::pair<u32, u32>, u32>::iterator found =
        functions.find(std::make_pair(module, candidate));

    if (found != functions.end()) {
        return {found->second};
    }

    IrObjectId none = {0};
    Module* owning = compilation->get_module(module);

    if (candidate == 0) {
        return none;
    }

    u32 node = owning->get_symbols()->get_candidate(candidate)->ast_node;

    if (node == 0 || owning->get_ast()->get_node(node)->get_kind() != AST_FUNCTION
        || is_generic(module, node)) {
        return none;
    }

    // a method of a struct, a class, a union (record 0064) or an enum
    // (record 0043); a free function's scope is the module's
    u32 holder = holder_of(module, candidate);
    AstNodeKind held = holder == 0
                           ? AST_UNKNOWN
                           : owning->get_ast()->get_node(holder)->get_kind();

    if (held != AST_STRUCT && held != AST_CLASS && held != AST_UNION
        && held != AST_ENUM) {
        holder = 0;
    } else if (is_generic(module, holder)) {
        return none;
    }

    if (!declare_function(module, node, holder)) {
        return none;
    }

    return {functions[std::make_pair(module, candidate)]};
}

void IrLowerer::use_slot(IrTypeId receiver, u32 slot) {
    used_slots.insert(std::make_pair(receiver.index, slot));
}

IrTypeId IrLowerer::type_of(u32 module, u32 type) {
    return translator.translate(module, type);
}

void IrLowerer::fail(const std::string& message) {
    if (error.size() == 0) {
        error = message;
    }
}

// An object for every function first, so a call can name one declared
// further down or in another module. A function of 'std.low_io' is a native
// (record 0030), and the entry module's 'main' is the one called 'main'. A
// struct's and a class's methods are functions too, named after it
// the program's entry point, the one root a function is; module 0 is the
// one hdc was given
bool IrLowerer::declare_main() {
    Module* module = compilation->get_module(0);
    AstQuery query;

    query.set_module(module);

    for (u32 node : query.get_functions()) {
        if (query.get_declaration_name(node) == "main"
            && !is_generic(0, node)) {
            if (!declare_function(0, node, 0)) {
                return false;
            }

            // record 0051: the entry the program starts at is another
            // function, which builds the list this one is given
            if (query.get_params(node).size() == 1) {
                IrTypeTable* types = program->get_types();
                u32 own = module->get_symbols()->candidate_of(node);
                IrObjectId taken = function_of(0, own);
                IrTypeId result =
                    program->get_signature(program->get_function(taken).signature)
                        .result;

                entry_of_list = program->add_function(
                    unique("main"),
                    program->signature({types->scalar(IR_B32),
                                        types->pointer(IR_SPACE_GENERIC)},
                                       result),
                    IR_FORM_STRUCTURED);
                entry_taking = own;
            }

            return true;
        }
    }

    return true;
}

// Record 0084: what the runtime gives is a root as 'main' is. Nothing in the
// IR reaches it, since a program calls a native and the two meet only in hasm
bool IrLowerer::declare_runtime() {
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        if (!in_runtime(i)
            || compilation->get_module(i)->get_name() == "runtime.native") {
            continue;
        }

        AstQuery query;

        query.set_module(compilation->get_module(i));

        for (u32 node : query.get_functions()) {
            if (query.get_declaration_name(node).compare(0, 2, "__") == 0
                && !is_generic(i, node) && !declare_function(i, node, 0)) {
                return false;
            }
        }
    }

    return true;
}

bool IrLowerer::lower_entry() {
    if (entry_of_list.index == 0) {
        return true;
    }

    FunctionLowerer body(this, program);

    return body.lower_entry(entry_taking, entry_of_list) && error.size() == 0;
}

// Question 80: an aggregate is never a value. One given by value is a copy
// the caller made and passes by its address; one given back is built where
// the caller says, a pointer passed before the parameters. A method's object
// comes first of all, where a 'vcall' finds it (question 83)
bool IrLowerer::declare_function(u32 i, u32 node, u32 holder) {
    Module* module = compilation->get_module(i);
    SymbolTable* symbols = module->get_symbols();
    IrTypeTable* types = program->get_types();
    IrTypeId pointer = types->pointer(IR_SPACE_GENERIC);
    u32 candidate = symbols->candidate_of(node);
    AstQuery query;

    query.set_module(module);

    if (candidate == 0) {
        return true;
    }

    std::vector<u32> written = module->get_types()->get_arguments(
        symbols->get_candidate(candidate)->type);
    std::vector<IrTypeId> parameters;
    IrTypeId result = written.size() == 0 ? IrTypeId{0}
                                          : type_of(i, written.back());
    u8 shape = 0;

    if (holder != 0) {
        parameters.push_back(pointer);
        shape |= SHAPE_METHOD;
    }

    if (types->is_aggregate(result)) {
        if (!lowerable(result)) {
            fail("not lowered yet: a function giving back a union or an enum ("
                 + types->name_of(result) + ")");
            return false;
        }

        parameters.push_back(pointer);
        result.index = 0;
        shape |= SHAPE_DESTINATION;
    }

    for (u32 p = 0; p + 1 < written.size(); p++) {
        IrTypeId one = type_of(i, written[p]);

        if (one.index == 0 || !lowerable(one)) {
            fail("not lowered yet: a parameter of a union, an enum or a "
                 "function ("
                 + (one.index == 0 ? std::string("no type")
                                   : types->name_of(one))
                 + ")");
            return false;
        }

        // a struct by value is the caller's copy, given by its address; a
        // fixed array decays to the address of its first element, as C++
        // passes one (record 0077, step 2)
        parameters.push_back(types->is_aggregate(one)
                                     || types->get_type(one)->kind == IR_ARRAY
                                 ? pointer
                                 : one);
    }

    std::string name = query.get_declaration_name(node);

    // record 0051: 'main' taking one list is not where the program starts,
    // and the function that is keeps the name
    if (i == 0 && holder == 0 && name == "main" && written.size() == 2) {
        name = "main.taking_a_list";
    } else if (holder != 0) {
        name = types->get_aggregate(translator.translate_declaration(i, holder))
                   ->name
             + "." + name;
    } else if ((in_runtime(i) || i == compilation->get_support_module())
               && name.compare(0, 2, "__") == 0) {
        // record 0084: what the runtime gives keeps the name a native is
        // called by, and the call finds it when hasm puts the two together;
        // the support package's '__pow' keeps it too, to be read as one
    } else if (!(i == 0 && name == "main")) {
        name = module->get_name().size() > 0 ? module->get_name() + "." + name
                                             : name;
    }

    // record 0030's rule, and record 0084's for the module of the runtime
    // that stands on what is written in assembly
    bool native = holder == 0
               && (module->get_name() == "std.low_io"
                   || (in_runtime(i) && module->get_name() == "runtime.native"));
    u32 signature = program->signature(parameters, result);
    IrObjectId made =
        native ? program->add_native(query.get_declaration_name(node), signature)
               : program->add_function(unique(name), signature,
                                       IR_FORM_STRUCTURED);

    functions[std::make_pair(i, candidate)] = made.index;
    shapes[made.index] = shape;

    if (!program->get_object(made).native) {
        bodies.push_back(std::make_pair(i, node));
    }

    return true;
}

// The same types a local may have; what a struct's global runs is in
// FunctionLowerer::lower_globals
bool IrLowerer::declare_globals() {
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        Module* module = compilation->get_module(i);
        SymbolTable* symbols = module->get_symbols();
        AstQuery query;

        query.set_module(module);

        for (u32 statement : query.get_global_variables()) {
            for (u32 binding = module->get_ast()->get_node(statement)
                                   ->get_children();
                 binding != 0;
                 binding = module->get_ast()->get_node(binding)->get_sibling()) {
                u32 candidate = symbols->candidate_of(binding);

                if (candidate == 0) {
                    fail("not lowered yet: a global that takes a value apart");
                    return false;
                }

                IrTypeId type =
                    type_of(i, symbols->get_candidate(candidate)->type);

                if (type.index == 0 || !lowerable(type)) {
                    fail("not lowered yet: a global of a union, an enum or a "
                         "function ("
                         + (type.index == 0 ? std::string("no type")
                                            : program->get_types()->name_of(type))
                         + ")");
                    return false;
                }

                // the binding's name is the identifier under its
                // AST_BINDING_NAME
                std::string name;

                for (u32 part = module->get_ast()->get_node(binding)
                                    ->get_children();
                     part != 0;
                     part = module->get_ast()->get_node(part)->get_sibling()) {
                    AstNode* node = module->get_ast()->get_node(part);

                    if (node->get_kind() == AST_BINDING_NAME
                        && node->get_children() != 0) {
                        name = std::string(module->get_token_value(
                            module->get_ast()
                                ->get_node(node->get_children())
                                ->get_token()));
                    }
                }

                if (module->get_name().size() > 0) {
                    name = module->get_name() + "." + name;
                }

                globals[std::make_pair(i, candidate)] =
                    program->add_zeroed(unique(name), type).index;
            }
        }
    }

    return true;
}

// Every body asked for, every constructor, and every slot of a vtable some
// 'vcall' goes through -- each may ask for more, so until nothing is left
bool IrLowerer::drain() {
    while (true) {
        if (next_body < bodies.size()) {
            std::pair<u32, u32> one = bodies[next_body++];
            Module* module = compilation->get_module(one.first);
            u32 candidate = module->get_symbols()->candidate_of(one.second);
            FunctionLowerer body(this, program);

            if (!body.lower(one.first, one.second,
                            function_of(one.first, candidate))
                || error.size() > 0) {
                return false;
            }

            continue;
        }

        if (next_adapter < adapters.size()) {
            AdapterJob job = adapters[next_adapter++];
            FunctionLowerer body(this, program);

            if (!body.lower_adapter(job) || error.size() > 0) {
                return false;
            }

            continue;
        }

        if (next_closure < closures.size()) {
            ClosureJob job = closures[next_closure++];
            FunctionLowerer body(this, program);

            if (!body.lower_closure(job) || error.size() > 0) {
                return false;
            }

            continue;
        }

        if (next_structor < structors.size()) {
            StructorJob job = structors[next_structor++];
            FunctionLowerer body(this, program);

            if (!body.lower_structor(job) || error.size() > 0) {
                return false;
            }

            continue;
        }

        if (!fill_vtables()) {
            return error.size() == 0;
        }
    }
}

// whether a slot was filled, which may have asked for a body
bool IrLowerer::fill_vtables() {
    IrTypeTable* types = program->get_types();
    u32 each = target->pointer_size;
    bool filled = false;

    for (u32 at = 0; at < vtable_classes.size() && error.size() == 0; at++) {
        IrTypeId type = {vtable_classes[at]};
        const IrClass* entry = program->get_classes()->get_class(type);

        for (u32 s = 1; s < entry->slots.size(); s++) {
            std::pair<u32, u32> mine = std::make_pair(type.index, s);
            std::pair<u32, u32> used =
                std::make_pair(introducer_of(type, s).index, s);

            if (filled_slots.count(mine) > 0 || used_slots.count(used) == 0) {
                continue;
            }

            const IrSlot& slot = entry->slots[s];
            IrObjectId function = function_of(slot.module, slot.candidate);

            filled_slots.insert(mine);
            filled = true;

            if (function.index == 0) {
                fail("not lowered yet: the slot '" + slot.name + "' of '"
                     + types->get_aggregate(type)->name + "'");
                return false;
            }

            program->add_relocation({vtables[type.index]}, (s + 1) * each,
                                    function);
        }
    }

    return filled;
}

bool IrLowerer::lower_globals() {
    for (u32 i = 0; i < compilation->get_module_count(); i++) {
        Module* module = compilation->get_module(i);
        AstQuery query;

        query.set_module(module);

        if (query.get_global_variables().size() == 0) {
            continue;
        }

        std::string name = module->get_name().size() > 0
                               ? module->get_name() + ".globals"
                               : "globals";
        IrObjectId made = program->add_function(
            unique(name), program->signature({}, {0}), IR_FORM_STRUCTURED);
        FunctionLowerer body(this, program);

        program->add_initialiser(made);

        std::vector<GlobalEnd> ending;

        if (!body.lower_globals(i, made, ending)) {
            return false;
        }

        // C++ ends a global after 'main' returns, last built first
        if (ending.size() > 0) {
            IrObjectId finaliser = program->add_function(
                unique(name + ".end"), program->signature({}, {0}),
                IR_FORM_STRUCTURED);

            program->add_finaliser(finaliser);

            FunctionLowerer ends(this, program);

            if (!ends.lower_global_ends(i, finaliser, ending)) {
                return false;
            }
        }
    }

    return true;
}

bool IrLowerer::in_runtime(u32 module) {
    u32 root = compilation->get_runtime_root();

    return root != INVALID_ROOT
        && compilation->get_module(module)->get_root() == root;
}

std::string IrLowerer::unique(const std::string& name) {
    u32 taken = names[name]++;

    return taken > 0 ? name + "#" + std::to_string(taken) : name;
}

u8 IrLowerer::shape_of(IrObjectId function) {
    std::map<u32, u8>::iterator found = shapes.find(function.index);

    return found == shapes.end() ? 0 : found->second;
}

u32 IrLowerer::holder_of(u32 module_index, u32 candidate) {
    SymbolTable* table = compilation->get_module(module_index)->get_symbols();
    u32 inside = table->scope_owned_by(table->get_candidate(candidate)->ast_node);

    if (inside == 0) {
        return 0;
    }

    u32 around = table->get_scope(inside)->parent;

    return around == 0 ? 0 : table->get_scope(around)->owner;
}

IrTypeId IrLowerer::type_of_declaration(u32 module, u32 declaration) {
    return translator.translate_declaration(module, declaration);
}

bool IrLowerer::lowerable(IrTypeId type) {
    IrTypeTable* types = program->get_types();
    const IrType* entry = types->get_type(type);

    if (entry->kind == IR_ARRAY) {
        return lowerable(entry->element);
    }

    if (!types->is_aggregate(type)) {
        return true;
    }

    IrAggregate* aggregate = types->get_aggregate(type);

    // record 0058: '{env, call}', two pointers
    if (is_function_value(type)) {
        return true;
    }

    // record 0067: a tuple, a struct per shape, holds what its elements do
    if (is_tuple(type)) {
        for (const IrField& field : aggregate->fields) {
            if (!lowerable(field.type)) {
                return false;
            }
        }

        return true;
    }

    AstNodeKind declared =
        aggregate->declaration == 0
            ? AST_UNKNOWN
            : compilation->get_module(aggregate->module)->get_ast()
                  ->get_node(aggregate->declaration)->get_kind();

    // record 0043: an enum is '{tag; payload}', its payload a union of one
    // struct per variant that carries something (declared by the variant);
    // record 0064: a union is C's
    if (!(entry->kind == IR_STRUCT && declared == AST_STRUCT)
        && !(entry->kind == IR_CLASS && declared == AST_CLASS)
        && !(entry->kind == IR_STRUCT && declared == AST_ENUM)
        && !(entry->kind == IR_UNION && declared == AST_ENUM)
        && !(entry->kind == IR_STRUCT && declared == AST_FIELD)
        && !(entry->kind == IR_UNION && declared == AST_UNION)) {
        return false;
    }

    if (aggregate->base.index != 0 && !lowerable(aggregate->base)) {
        return false;
    }

    for (const IrField& field : aggregate->fields) {
        if (!lowerable(field.type)) {
            return false;
        }
    }

    return true;
}

IrObjectId IrLowerer::structor(StructorKind kind, IrTypeId type, u32 init) {
    std::vector<u32> key = {(u32) kind, type.index, init};
    std::map<std::vector<u32>, u32>::iterator found = made_structors.find(key);

    if (found != made_structors.end()) {
        return {found->second};
    }

    IrTypeTable* types = program->get_types();
    IrTypeId pointer = types->pointer(IR_SPACE_GENERIC);
    IrAggregate* aggregate = types->get_aggregate(type);
    std::string name = aggregate->name;
    std::string last = name.substr(name.rfind('.') == std::string::npos
                                       ? 0
                                       : name.rfind('.') + 1);
    std::vector<IrTypeId> parameters = {pointer};

    switch (kind) {
    case STRUCTOR_CONSTRUCT: {
        name += "." + last;

        // the 'init''s own parameters follow the object
        if (init != 0) {
            IrSignature taken = program->get_signature(
                program->get_function(function_of(aggregate->module, init))
                    .signature);

            for (u32 p = 1; p < taken.parameters.size(); p++) {
                parameters.push_back(taken.parameters[p]);
            }
        }

        break;
    }

    case STRUCTOR_COPY:
        name += "." + last + "(copy)";
        parameters.push_back(pointer);
        break;

    case STRUCTOR_DESTROY:
        name += ".~" + last;
        break;

    case STRUCTOR_ASSIGN:
        name += ".assign";
        parameters.push_back(pointer);
        break;

    default:
        name += ".move_assign";
        parameters.push_back(pointer);
        break;
    }

    IrObjectId made = program->add_function(
        unique(name), program->signature(parameters, {0}), IR_FORM_STRUCTURED);
    StructorJob job;

    job.kind = kind;
    job.type = type;
    job.init = init;
    job.function = made;
    made_structors[key] = made.index;
    structor_index[made.index] = (u32) structors.size();
    structors.push_back(job);

    return made;
}

const StructorJob& IrLowerer::get_structor(IrObjectId function) {
    return structors[structor_index[function.index]];
}

// A method of the struct by name and number of parameters, and for an 'init'
// of one parameter, what that parameter is: 1 one of this struct, by value
// or by 'T&'; 2 a 'T&&' of it. Whichever parameter count, 'kind' 0 asks
// nothing more
u32 IrLowerer::method_named(IrTypeId type, const std::string& name,
                            u32 parameters, u8 kind) {
    IrAggregate* aggregate = program->get_types()->get_aggregate(type);

    // a tuple is a struct no declaration holds (record 0067): no methods
    if (aggregate->declaration == 0) {
        return 0;
    }

    Module* module = compilation->get_module(aggregate->module);
    SymbolTable* table = module->get_symbols();
    TypeTable* types = module->get_types();
    AstQuery query;

    query.set_module(module);

    for (u32 member : query.get_members(aggregate->declaration)) {
        if (module->get_ast()->get_node(member)->get_kind() != AST_FUNCTION
            || query.get_declaration_name(member) != name) {
            continue;
        }

        u32 candidate = table->candidate_of(member);

        if (candidate == 0) {
            continue;
        }

        std::vector<u32> written =
            types->get_arguments(table->get_candidate(candidate)->type);

        if (written.size() != parameters + 1) {
            continue;
        }

        if (kind == 0) {
            return candidate;
        }

        u32 raw = written[0];
        bool moved = types->get_type(raw)->kind == TYPE_MOVE_REFERENCE;
        Type* inside = types->get_type(types->value_of(raw));
        bool mine = inside->kind == TYPE_NAMED
                 && inside->module == aggregate->module
                 && inside->subject
                        == table->candidate_of(aggregate->declaration);

        if (mine && moved == (kind == 2)) {
            return candidate;
        }
    }

    return 0;
}

u32 IrLowerer::init_from(IrTypeId type, u32 caller, u32 given) {
    IrAggregate* aggregate = program->get_types()->get_aggregate(type);
    Module* module = compilation->get_module(aggregate->module);
    SymbolTable* table = module->get_symbols();
    TypeTable* types = module->get_types();
    u32 value = compilation->get_module(caller)->get_types()->value_of(given);
    AstQuery query;

    query.set_module(module);

    // its own 'init's only, which is record 0026's rule about construction
    for (u32 member : query.get_members(aggregate->declaration)) {
        if (module->get_ast()->get_node(member)->get_kind() != AST_FUNCTION
            || query.get_declaration_name(member) != "init") {
            continue;
        }

        u32 candidate = table->candidate_of(member);

        if (candidate == 0) {
            continue;
        }

        std::vector<u32> written =
            types->get_arguments(table->get_candidate(candidate)->type);

        if (written.size() != 2) {
            continue;
        }

        // written in the struct's module, read in the caller's (record 0016)
        u32 taken =
            type_builder.translate(caller, aggregate->module, written[0]);

        if (taken == given || taken == value) {
            return candidate;
        }
    }

    return 0;
}

u32 IrLowerer::destroy_of(IrTypeId type) {
    return method_named(type, "destroy", 0, 0);
}

u32 IrLowerer::copy_init_of(IrTypeId type) {
    return method_named(type, "init", 1, 1);
}

u32 IrLowerer::move_init_of(IrTypeId type) {
    return method_named(type, "init", 1, 2);
}

u32 IrLowerer::empty_init_of(IrTypeId type) {
    return method_named(type, "init", 0, 0);
}

bool IrLowerer::is_function_value(IrTypeId type) {
    IrTypeTable* types = program->get_types();

    if (!types->is_aggregate(type)) {
        return false;
    }

    IrAggregate* aggregate = types->get_aggregate(type);

    return aggregate->declaration == 0 && aggregate->source_type != 0
        && compilation->get_module(aggregate->module)->get_types()
                   ->get_type(aggregate->source_type)->kind
               == TYPE_FUNCTION;
}

u32 IrLowerer::signature_of_value(u32 module, u32 type, bool& destination) {
    TypeTable* table = compilation->get_module(module)->get_types();
    std::vector<u32> written = table->get_arguments(table->value_of(type));
    IrTypeTable* types = program->get_types();
    IrTypeId pointer = types->pointer(IR_SPACE_GENERIC);
    std::vector<IrTypeId> parameters = {pointer};
    IrTypeId result = written.size() == 0 ? IrTypeId{0}
                                          : type_of(module, written.back());

    destination = false;

    if (types->is_aggregate(result)) {
        parameters.push_back(pointer);
        result.index = 0;
        destination = true;
    }

    for (u32 p = 0; p + 1 < written.size(); p++) {
        IrTypeId one = type_of(module, written[p]);

        if (one.index == 0 || !lowerable(one)) {
            fail("not lowered yet: a closure's parameter of a union or an "
                 "enum");
            return 0;
        }

        parameters.push_back(types->is_aggregate(one)
                                     || types->get_type(one)->kind == IR_ARRAY
                                 ? pointer
                                 : one);
    }

    return program->signature(parameters, result);
}

IrObjectId IrLowerer::closure_of(u32 module, u32 node, IrTypeId holder) {
    std::pair<u32, u32> key = std::make_pair(module, node);
    std::map<std::pair<u32, u32>, u32>::iterator found =
        made_closures.find(key);

    if (found != made_closures.end()) {
        return closures[found->second].function;
    }

    Module* owning = compilation->get_module(module);
    u32 type = owning->get_resolutions()->get(node)->type;
    bool destination = false;
    u32 signature = signature_of_value(module, type, destination);

    if (error.size() > 0) {
        return {0};
    }

    ClosureJob job;
    IrTypeTable* types = program->get_types();
    std::string name = unique("closure");

    job.module = module;
    job.node = node;
    job.holder = holder;
    job.function = program->add_function(name, signature, IR_FORM_STRUCTURED);
    job.captures = captures_of(module, node, job.uses_self);
    job.environment.index = 0;
    shapes[job.function.index] = destination ? SHAPE_DESTINATION : 0;

    if (job.captures.size() > 0 || job.uses_self) {
        std::vector<IrField> fields;
        IrField field;

        field.type = types->pointer(IR_SPACE_GENERIC);
        field.candidate = 0;

        for (u32 i = 0; i < job.captures.size(); i++) {
            field.name = "c" + std::to_string(i);
            fields.push_back(field);
        }

        if (job.uses_self) {
            field.name = "self";
            fields.push_back(field);
        }

        job.environment = types->aggregate(IR_STRUCT, name + ".env");

        IrAggregate* aggregate = types->get_aggregate(job.environment);

        aggregate->fields = fields;
        aggregate->pod_for_layout = true;
        aggregate->module = module;
    }

    made_closures[key] = (u32) closures.size();
    closures.push_back(job);

    return job.function;
}

IrObjectId IrLowerer::adapter_of(u32 module, u32 candidate, IrTypeId from,
                                 u32 at, u32 type) {
    std::vector<u32> key = {module, candidate, from.index};
    std::map<std::vector<u32>, u32>::iterator found = made_adapters.find(key);

    if (found != made_adapters.end()) {
        return adapters[found->second].function;
    }

    bool destination = false;
    u32 signature = signature_of_value(at, type, destination);

    if (error.size() > 0) {
        return {0};
    }

    AdapterJob job;

    job.module = module;
    job.candidate = candidate;
    job.from = from;
    job.method = from.index != 0;
    job.function = program->add_function(unique("adapter"), signature,
                                         IR_FORM_STRUCTURED);
    shapes[job.function.index] = destination ? SHAPE_DESTINATION : 0;
    made_adapters[key] = (u32) adapters.size();
    adapters.push_back(job);

    return job.function;
}

const ClosureJob& IrLowerer::closure_job(u32 module, u32 node) {
    return closures[made_closures[std::make_pair(module, node)]];
}

// the emitter's own walk (Emitter::captures_of), so the two paths capture
// the same names
std::vector<u32> IrLowerer::captures_of(u32 module_index, u32 closure,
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

    std::vector<u32> ordered;

    for (u32 one : found) {
        ordered.insert(ordered.begin(), one);
    }

    return ordered;
}

u32 IrLowerer::enum_of_variant(u32 module, u32 candidate) {
    SymbolTable* table = compilation->get_module(module)->get_symbols();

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

u32 IrLowerer::translate_type(u32 into, u32 from, u32 type) {
    return into == from ? type : type_builder.translate(into, from, type);
}

bool IrLowerer::is_tuple(IrTypeId type) {
    IrTypeTable* types = program->get_types();

    if (!types->is_aggregate(type)) {
        return false;
    }

    IrAggregate* aggregate = types->get_aggregate(type);

    return aggregate->declaration == 0 && aggregate->source_type != 0
        && compilation->get_module(aggregate->module)->get_types()
                   ->get_type(aggregate->source_type)->kind
               == TYPE_TUPLE;
}

bool IrLowerer::has_init(IrTypeId type) {
    IrAggregate* aggregate = program->get_types()->get_aggregate(type);

    if (aggregate->declaration == 0) {
        return false;
    }

    Module* module = compilation->get_module(aggregate->module);
    AstQuery query;

    query.set_module(module);

    for (u32 member : query.get_members(aggregate->declaration)) {
        if (module->get_ast()->get_node(member)->get_kind() == AST_FUNCTION
            && query.get_declaration_name(member) == "init") {
            return true;
        }
    }

    return false;
}

// Record 0043: an enum whose variants carry something, '{tag; payload}'.
// Which member of the payload is alive is the tag's to say, so ending,
// copying and assigning one is a question about the variants' fields
bool IrLowerer::is_tagged(IrTypeId type) {
    IrTypeTable* types = program->get_types();

    if (!types->is_aggregate(type) || types->get_type(type)->kind != IR_STRUCT) {
        return false;
    }

    IrAggregate* aggregate = types->get_aggregate(type);

    return aggregate->declaration != 0 && aggregate->fields.size() == 2
        && compilation->get_module(aggregate->module)->get_ast()
                   ->get_node(aggregate->declaration)->get_kind()
               == AST_ENUM;
}

// whether a field of some variant answers 'asked': 0 has a destructor, 1
// copies by an 'init'
bool IrLowerer::variants_ask(IrTypeId type, u8 asked) {
    IrTypeTable* types = program->get_types();
    IrTypeId payload = types->get_aggregate(type)->fields[1].type;

    for (const IrField& member : types->get_aggregate(payload)->fields) {
        for (const IrField& field : types->get_aggregate(member.type)->fields) {
            if ((asked == 0 && has_destructor(field.type))
                || (asked == 1 && copies_by_init(field.type))) {
                return true;
            }
        }
    }

    return false;
}

bool IrLowerer::has_destructor(IrTypeId type) {
    IrTypeTable* types = program->get_types();

    if (types->get_type(type)->kind == IR_ARRAY) {
        return has_destructor(types->get_type(type)->element);
    }

    if (is_tagged(type)) {
        return variants_ask(type, 0);
    }

    if (!types->is_aggregate(type) || types->get_type(type)->kind == IR_UNION) {
        return false;
    }

    IrAggregate* aggregate = types->get_aggregate(type);

    if (destroy_of(type) != 0
        || (aggregate->base.index != 0 && has_destructor(aggregate->base))) {
        return true;
    }

    for (const IrField& field : aggregate->fields) {
        if (has_destructor(field.type)) {
            return true;
        }
    }

    return false;
}

// a class always is: its copy writes its own vptr, which the bytes of what
// it is copied from -- perhaps a class derived from it -- would not
bool IrLowerer::copies_by_init(IrTypeId type) {
    IrTypeTable* types = program->get_types();

    if (types->get_type(type)->kind == IR_ARRAY) {
        return copies_by_init(types->get_type(type)->element);
    }

    if (is_tagged(type)) {
        return variants_ask(type, 1);
    }

    if (types->get_type(type)->kind == IR_CLASS) {
        return true;
    }

    if (types->get_type(type)->kind != IR_STRUCT) {
        return false;
    }

    IrAggregate* aggregate = types->get_aggregate(type);

    if (copy_init_of(type) != 0
        || (aggregate->base.index != 0 && copies_by_init(aggregate->base))) {
        return true;
    }

    for (const IrField& field : aggregate->fields) {
        if (copies_by_init(field.type)) {
            return true;
        }
    }

    return false;
}

// record 0026: a field with a value written on it is given that value by
// every constructor, the implicit one included
// a class always is, since building one writes its vptr
bool IrLowerer::constructs(IrTypeId type) {
    IrTypeTable* types = program->get_types();

    if (types->get_type(type)->kind == IR_ARRAY) {
        return constructs(types->get_type(type)->element);
    }

    if (types->get_type(type)->kind == IR_CLASS) {
        return true;
    }

    u8 kind = types->get_type(type)->kind;

    if (kind != IR_STRUCT && kind != IR_UNION) {
        return false;
    }

    IrAggregate* aggregate = types->get_aggregate(type);
    Module* module = compilation->get_module(aggregate->module);
    AstQuery query;

    query.set_module(module);

    // a union is built when it writes an 'init' or gives a field a value
    // (record 0064); an enum's payload is a union whose members are variants,
    // and what a variant writes is its tag or its default, never a field's
    if (kind == IR_UNION
        && (aggregate->declaration == 0
            || module->get_ast()->get_node(aggregate->declaration)->get_kind()
                   != AST_UNION)) {
        return false;
    }

    if (has_init(type)
        || (aggregate->base.index != 0 && constructs(aggregate->base))) {
        return true;
    }

    for (const IrField& field : aggregate->fields) {
        u32 node = field.candidate == 0
                       ? 0
                       : module->get_symbols()->get_candidate(field.candidate)
                             ->ast_node;

        if ((node != 0 && query.get_binding_expression(node) != 0)
            || (kind == IR_STRUCT && constructs(field.type))) {
            return true;
        }
    }

    return false;
}

bool IrLowerer::declares_copy(IrTypeId type) {
    u8 kind = program->get_types()->get_type(type)->kind;

    // record 0031 one level down: the member alive is destroyed, then the
    // other's is copied in, whenever either says how
    if (is_tagged(type)) {
        return variants_ask(type, 0) || variants_ask(type, 1);
    }

    return (kind == IR_STRUCT || kind == IR_CLASS)
        && (copy_init_of(type) != 0 || assigns_by_field(type));
}

bool IrLowerer::assigns_by_field(IrTypeId type) {
    u8 kind = program->get_types()->get_type(type)->kind;

    if ((kind != IR_STRUCT && kind != IR_CLASS) || copy_init_of(type) != 0) {
        return false;
    }

    IrAggregate* aggregate = program->get_types()->get_aggregate(type);

    if (aggregate->base.index != 0 && declares_copy(aggregate->base)) {
        return true;
    }

    for (const IrField& field : aggregate->fields) {
        if (declares_copy(field.type)) {
            return true;
        }
    }

    return false;
}

IrObjectId IrLowerer::vtable_of(IrTypeId type) {
    std::map<u32, u32>::iterator found = vtables.find(type.index);

    if (found != vtables.end()) {
        return {found->second};
    }

    const IrClass* entry = program->get_classes()->get_class(type);
    IrTypeTable* types = program->get_types();
    u32 each = target->pointer_size;
    u32 count = (u32) entry->slots.size() + 1;
    IrObjectId table = program->add_data(
        unique(types->get_aggregate(type)->name + ".vtable"),
        types->array(types->pointer(IR_SPACE_GENERIC), count),
        std::vector<u8>(count * each, 0), true);

    vtables[type.index] = table.index;
    vtable_classes.push_back(type.index);
    program->add_relocation(table, 0, descriptor_of(type));

    // the destructor always, since ending one is always written; the other
    // slots when a 'vcall' through them is (fill_vtables)
    program->add_relocation(table, each, structor(STRUCTOR_DESTROY, type, 0));

    return table;
}

// version 1 (record 0077, stage 1): the name, the size, the base's
IrObjectId IrLowerer::descriptor_of(IrTypeId type) {
    std::map<u32, u32>::iterator found = descriptors.find(type.index);

    if (found != descriptors.end()) {
        return {found->second};
    }

    IrTypeTable* types = program->get_types();
    IrAggregate* aggregate = types->get_aggregate(type);
    std::string name = aggregate->name;
    IrTypeId base = aggregate->base;
    u32 each = target->pointer_size;
    LayoutTable layouts;

    layouts.set_target(target);
    layouts.set_types(types);
    layouts.lay_out_all();

    u64 size = layouts.size_of(type);
    std::vector<u8> bytes(3 * each, 0);

    for (u32 i = 0; i < each; i++) {
        u32 at = target->big_endian ? each - 1 - i : i;

        bytes[each + at] = (u8) (size >> (8 * i));
    }

    IrObjectId made = program->add_data(
        unique(name + ".descriptor"),
        types->array(types->pointer(IR_SPACE_GENERIC), 3), bytes, true);

    descriptors[type.index] = made.index;
    program->add_relocation(made, 0, text(name));

    if (base.index != 0 && types->get_type(base)->kind == IR_CLASS) {
        program->add_relocation(made, 2 * each, descriptor_of(base));
    }

    return made;
}

i32 IrLowerer::slot_of_method(u32 module, u32 candidate) {
    u32 declaration = holder_of(module, candidate);

    if (declaration == 0
        || compilation->get_module(module)->get_ast()->get_node(declaration)
                   ->get_kind()
               != AST_CLASS) {
        return -1;
    }

    return program->get_classes()->slot_of(
        type_of_declaration(module, declaration), module, candidate);
}

IrTypeId IrLowerer::receiver_type(u32 module, u32 candidate) {
    IrTypeId holding = type_of_declaration(module, holder_of(module, candidate));
    i32 slot = slot_of_method(module, candidate);

    return slot < 0 ? holding : introducer_of(holding, (u32) slot);
}

IrTypeId IrLowerer::top_class(IrTypeId type) {
    return introducer_of(type, 0);
}

// a base's slots are the first of its derived class's, so the class that
// introduced a slot is the highest one whose vtable is that long
IrTypeId IrLowerer::introducer_of(IrTypeId type, u32 slot) {
    IrTypeTable* types = program->get_types();

    while (true) {
        IrTypeId base = types->get_aggregate(type)->base;

        if (base.index == 0 || types->get_type(base)->kind != IR_CLASS
            || program->get_classes()->get_class(base)->slots.size() <= slot) {
            return type;
        }

        type = base;
    }
}

// question 88: always, after the lowering and after flatten. A failure here
// is the compiler's bug, never the program's
bool IrLowerer::verify(const std::string& when) {
    IrVerifier verifier;

    verifier.set_program(program);

    if (verifier.verify()) {
        return true;
    }

    fail("the IR does not verify after " + when + ": "
         + verifier.get_errors()[0].message);

    return false;
}

bool IrLowerer::is_generic(u32 module_index, u32 declaration) {
    Module* module = compilation->get_module(module_index);
    AstQuery query;

    query.set_module(module);

    if (query.get_generic_parameters(declaration).size() == 0) {
        return false;
    }

    return module->get_instantiation(
               module->get_symbols()->candidate_of(declaration))
        == nullptr;
}
