#include <haard/backend/x86_64_writer.h>

#include <cmath>
#include <cstring>

using namespace haard;

// in the order record 0084 gives them
static const char* const ARGUMENTS[] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
static const u32 ARGUMENTS_IN_REGISTERS = 6;
static const u32 FLOATS_IN_REGISTERS = 8;

// a double's bits, as a 'mov' writes them
static std::string double_bits(double real) {
    u64 bits;

    std::memcpy(&bits, &real, sizeof bits);

    return std::to_string(bits);
}

X8664Writer::X8664Writer() {
    program = nullptr;
    target = nullptr;
    current = 0;
    frame_size = 0;
    fresh = 0;
    entry_points = true;
}

void X8664Writer::set_entry_points(bool written) {
    entry_points = written;
}

void X8664Writer::set_program(IrProgram* program) {
    this->program = program;
}

void X8664Writer::set_target(const Target* target) {
    this->target = target;
}

const std::string& X8664Writer::get_error() {
    return error;
}

bool X8664Writer::refuse(const std::string& what) {
    error = "the native back end does not write " + what + " yet";

    return false;
}

void X8664Writer::line(const std::string& written) {
    text << "    " << written << '\n';
}

std::string X8664Writer::quoted(const std::string& name) {
    return '"' + name + '"';
}

bool X8664Writer::write(std::ostream& out) {
    layouts.set_target(target);
    layouts.set_types(program->get_types());

    if (!layouts.lay_out_all()) {
        error = layouts.get_error();

        return false;
    }

    for (u32 i = 1; i < program->get_object_count(); i++) {
        IrObject& object = program->get_object({i});

        if (object.kind == IR_OBJECT_FUNCTION && !object.native
            && !write_function({i})) {
            return false;
        }
    }

    for (u32 i = 1; i < program->get_object_count(); i++) {
        if (program->get_object({i}).kind == IR_OBJECT_DATA) {
            write_data({i});
        }
    }

    text << ".text\n";

    if (entry_points) {
        write_order("__before_main", program->get_initialisers(), false);
        write_order("__after_main", program->get_finalisers(), true);
    }

    // what every division in the program stops at
    text << ".Ldivision_by_zero:\n";
    line("lea rdi, [rip + .Lmessage_division_by_zero]");
    line("call __abort_with");
    line("ud2");
    text << ".Lfloat_does_not_fit:\n";
    line("lea rdi, [rip + .Lmessage_float_does_not_fit]");
    line("call __abort_with");
    line("ud2");
    text << ".section .rodata\n";
    text << ".Lmessage_division_by_zero:\n";
    line(".asciz \"division by zero\"");
    text << ".Lmessage_float_does_not_fit:\n";
    line(".asciz \"a float that does not fit in the whole number\"");

    out << text.str();

    return true;
}

// the IR's initialisers in the order they were added, its finalisers the last
// first, which are the two functions the runtime's _start calls
void X8664Writer::write_order(const char* label,
                              const std::vector<IrObjectId>& functions,
                              bool backwards) {
    text << label << ":\n";

    for (u32 i = 0; i < functions.size(); i++) {
        u32 at = backwards ? (u32) functions.size() - 1 - i : i;

        line("call " + quoted(program->get_object(functions[at]).name));
    }

    line("ret");
}

// a datum in the section its kind asks for: read only, zeroed, or written. Its
// bytes are the target's already, and where one holds another object's address
// the eight of them are that address. Only the lowerer's vtables and descriptors
// hold one, and they are never zeroed
void X8664Writer::write_data(IrObjectId object) {
    IrObject& data = program->get_object(object);
    const std::vector<u8>& bytes = data.bytes;
    std::map<u32, IrObjectId> addresses;

    for (const IrRelocation& one : data.relocations) {
        addresses[one.offset] = one.target;
    }

    if (data.read_only) {
        text << ".section .rodata\n";
    } else if (data.zeroed) {
        text << ".bss\n";
    } else {
        text << ".data\n";
    }

    line(".balign " + std::to_string(layouts.align_of(data.type)));
    text << quoted(data.name) << ":\n";

    if (data.zeroed) {
        line(".zero " + std::to_string(layouts.size_of(data.type)));

        return;
    }

    for (u32 at = 0; at < bytes.size();) {
        if (addresses.count(at) != 0) {
            line(".quad " + quoted(program->get_object(addresses[at]).name));
            at += 8;
            continue;
        }

        std::string written = ".byte ";

        for (u32 i = 0; i < 16 && at < bytes.size() && addresses.count(at) == 0;
             i++, at++) {
            written += (i == 0 ? "" : ", ") + std::to_string(bytes[at]);
        }

        line(written);
    }
}

// every value its eight bytes, then every slot where its type asks. All of it
// is fixed when the function starts (question 13)
bool X8664Writer::lay_out_frame(IrFunction& function) {
    u32 size = (u32) function.values.size() * 8;

    slot_offsets.clear();

    for (IrBlockId block : function.order) {
        for (IrInstId id = function.get(block).first; id.index != 0;
             id = function.get(id).next) {
            const IrInst& inst = function.get(id);

            if (inst.opcode == IR_SLOT) {
                u32 align = layouts.align_of(inst.type);

                size += layouts.size_of(inst.type);
                size = (size + align - 1) / align * align;
                slot_offsets[id.index] = size;
            }
        }
    }

    frame_size = (size + 15) / 16 * 16;

    return true;
}

bool X8664Writer::write_function(IrObjectId object) {
    IrFunction& function = program->get_function(object);
    const IrSignature& signature = program->get_signature(function.signature);

    current = object.index;
    lay_out_frame(function);

    text << quoted(program->get_object(object).name) << ":\n";
    line("push rbp");
    line("mov rbp, rsp");
    line("sub rsp, " + std::to_string(frame_size));

    // each kind takes its own registers in turn, and what is left is on the
    // stack in order, above the saved rbp and the return address
    u32 whole = 0;
    u32 floats = 0;
    u32 stacked = 0;

    for (u32 i = 0; i < signature.parameters.size(); i++) {
        IrTypeId type = signature.parameters[i];
        u32 value = function.parameter(i).index;

        if (is_float(type) && floats < FLOATS_IN_REGISTERS) {
            from_xmm(floats++, type);
        } else if (!is_float(type) && whole < ARGUMENTS_IN_REGISTERS) {
            line(std::string("mov rax, ") + ARGUMENTS[whole++]);
        } else {
            line("mov rax, qword ptr [rbp + " + std::to_string(16 + stacked++ * 8)
                 + "]");
        }

        line("mov qword ptr " + place(value) + ", rax");
    }

    for (IrBlockId block : function.order) {
        text << block_label(block) << ":\n";

        for (IrInstId id = function.get(block).first; id.index != 0;
             id = function.get(id).next) {
            if (!write_instruction(function, id)) {
                return false;
            }
        }
    }

    return true;
}

std::string X8664Writer::place(u32 value) {
    return "[rbp - " + std::to_string(value * 8) + "]";
}

void X8664Writer::load(const char* reg, u32 value) {
    line(std::string("mov ") + reg + ", qword ptr " + place(value));
}

void X8664Writer::store_result(const IrInst& inst) {
    if (inst.result.index != 0) {
        line("mov qword ptr " + place(inst.result.index) + ", rax");
    }
}

// what the interpreter's 'bits' says: a bool is one bit
u32 X8664Writer::width_of(IrTypeId type) {
    switch (program->get_types()->get_type(type)->kind) {
    case IR_BOOL:
        return 1;

    case IR_B8:
        return 8;

    case IR_B16:
        return 16;

    case IR_B32:
    case IR_F32:
        return 32;

    default:
        return 64;
    }
}

bool X8664Writer::is_float(IrTypeId type) {
    u8 kind = program->get_types()->get_type(type)->kind;

    return kind == IR_F32 || kind == IR_F64;
}

void X8664Writer::mask(u32 width) {
    switch (width) {
    case 1:
        line("and eax, 1");
        break;

    case 8:
        line("movzx eax, al");
        break;

    case 16:
        line("movzx eax, ax");
        break;

    case 32:
        line("mov eax, eax");
        break;

    default:
        break;
    }
}

void X8664Writer::widen(const char* wide, u32 width) {
    bool first = std::string(wide) == "rax";

    switch (width) {
    case 8:
        line(std::string("movsx ") + wide + (first ? ", al" : ", cl"));
        break;

    case 16:
        line(std::string("movsx ") + wide + (first ? ", ax" : ", cx"));
        break;

    case 32:
        line(std::string("movsxd ") + wide + (first ? ", eax" : ", ecx"));
        break;

    default:
        break;
    }
}

std::string X8664Writer::block_label(IrBlockId block) {
    return ".L" + std::to_string(current) + "_" + std::to_string(block.index);
}

std::string X8664Writer::fresh_label() {
    fresh++;

    return ".Lt" + std::to_string(fresh);
}

bool X8664Writer::write_instruction(IrFunction& function, IrInstId id) {
    const IrInst& inst = function.get(id);
    IrOpcode opcode = (IrOpcode) inst.opcode;

    switch (opcode) {
    // a constant is held as a value is, zero extended from its width
    case IR_CONST:
        line("mov rax, " + std::to_string(function.constants[inst.extra]));
        store_result(inst);

        return true;

    case IR_NULL:
        line("xor eax, eax");
        store_result(inst);

        return true;

    case IR_ADDR:
        line("lea rax, [rip + " + quoted(program->get_object({inst.extra}).name)
             + "]");
        store_result(inst);

        return true;

    case IR_SIZE:
        line("mov rax, " + std::to_string(layouts.size_of(inst.type)));
        store_result(inst);

        return true;

    case IR_ADD:
    case IR_SUB:
    case IR_MUL:
    case IR_SDIV:
    case IR_UDIV:
    case IR_SREM:
    case IR_UREM:
    case IR_AND:
    case IR_OR:
    case IR_XOR:
    case IR_SHL:
    case IR_LSHR:
    case IR_ASHR:
        return write_binary(inst);

    case IR_FADD:
    case IR_FSUB:
    case IR_FMUL:
    case IR_FDIV:
        write_float_binary(inst);

        return true;

    // the sign bit flipped, a NaN's too, as C++'s '-'
    case IR_FNEG:
        load("rax", inst.a);

        if (width_of(inst.type) == 32) {
            line("mov ecx, 0x80000000");
            line("xor eax, ecx");
        } else {
            line("mov rcx, 0x8000000000000000");
            line("xor rax, rcx");
        }

        store_result(inst);

        return true;

    // towards minus infinity, 1, with the inexact exception suppressed, 8.
    // SSE4.1, which record 0084 accepts
    case IR_FFLOOR: {
        bool narrow = width_of(inst.type) == 32;

        to_xmm(0, inst.a, inst.type);
        line(narrow ? "roundss xmm0, xmm0, 9" : "roundsd xmm0, xmm0, 9");
        from_xmm(0, inst.type);
        store_result(inst);

        return true;
    }

    case IR_FEQ:
    case IR_FNE:
    case IR_FLT:
    case IR_FLE:
    case IR_FGT:
    case IR_FGE:
        write_float_comparison(inst);

        return true;

    case IR_SITOFP:
    case IR_UITOFP:
    case IR_FPTOSI:
    case IR_FPTOUI:
    case IR_FPEXT:
    case IR_FPTRUNC:
        write_float_conversion(function, inst);

        return true;

    case IR_NEG:
        load("rax", inst.a);
        line("neg rax");
        mask(width_of(inst.type));
        store_result(inst);

        return true;

    case IR_NOT:
        load("rax", inst.a);
        line("not rax");
        mask(width_of(inst.type));
        store_result(inst);

        return true;

    case IR_EQ:
    case IR_NE:
    case IR_SLT:
    case IR_SLE:
    case IR_SGT:
    case IR_SGE:
    case IR_ULT:
    case IR_ULE:
    case IR_UGT:
    case IR_UGE:
        write_comparison(inst, width_of(inst.type));

        return true;

    case IR_TRUNC:
    case IR_ZEXT:
    // a float's slot holds its bits as a whole number's does, so a bitcast
    // moves them as they are
    case IR_PTRTOINT:
    case IR_INTTOPTR:
    case IR_BITCAST:
        load("rax", inst.a);
        mask(width_of(inst.type));
        store_result(inst);

        return true;

    case IR_SEXT:
        load("rax", inst.a);
        widen("rax", width_of(function.get(IrValueId{inst.a}).type));
        mask(width_of(inst.type));
        store_result(inst);

        return true;

    case IR_SELECT:
        load("rax", inst.c);
        load("rcx", inst.b);
        load("rdx", inst.a);
        line("test rdx, rdx");
        line("cmovne rax, rcx");
        store_result(inst);

        return true;

    case IR_SLOT:
        line("lea rax, [rbp - " + std::to_string(slot_offsets[id.index]) + "]");
        store_result(inst);

        return true;

    case IR_LOAD:
        load("rcx", inst.a);

        switch (width_of(inst.type)) {
        case 1:
        case 8:
            line("movzx eax, byte ptr [rcx]");
            break;

        case 16:
            line("movzx eax, word ptr [rcx]");
            break;

        case 32:
            line("mov eax, dword ptr [rcx]");
            break;

        default:
            line("mov rax, qword ptr [rcx]");
            break;
        }

        store_result(inst);

        return true;

    case IR_STORE:
        load("rax", inst.a);
        load("rcx", inst.b);

        switch (width_of(inst.type)) {
        case 1:
        case 8:
            line("mov byte ptr [rcx], al");
            break;

        case 16:
            line("mov word ptr [rcx], ax");
            break;

        case 32:
            line("mov dword ptr [rcx], eax");
            break;

        default:
            line("mov qword ptr [rcx], rax");
            break;
        }

        return true;

    // an overlap is allowed, as for memmove, so it goes to the runtime
    case IR_COPY:
        load("rdi", inst.a);
        load("rsi", inst.b);
        line("mov rdx, " + std::to_string(layouts.size_of(inst.type)));
        line("call __copy");

        return true;

    case IR_FIELD:
        load("rax", inst.a);
        line("add rax, "
             + std::to_string(layouts.get_layout(inst.type)->offsets[inst.extra]));
        store_result(inst);

        return true;

    // the index is read as signed, as a pointer may step back. The lowerer widens
    // every index to 64 bits, so a narrower one is refused, not written unproven
    case IR_INDEX:
        if (width_of(function.get(IrValueId{inst.b}).type) != 64) {
            return refuse("an index narrower than 64 bits");
        }

        load("rax", inst.a);
        load("rcx", inst.b);
        line("mov rdx, " + std::to_string(layouts.size_of(inst.type)));
        line("imul rcx, rdx");
        line("add rax, rcx");
        store_result(inst);

        return true;

    // a negative index is a very large one when compared unsigned. 64 bits only, as
    // for 'index'
    case IR_CHECK_INDEX: {
        if (width_of(inst.type) != 64) {
            return refuse("a check_index narrower than 64 bits");
        }

        std::string in_range = fresh_label();

        load("rax", inst.a);
        load("rcx", inst.b);
        line("cmp rax, rcx");
        line("jb " + in_range);
        line("mov rdi, rax");
        line("mov rsi, rcx");
        line("call __index_failed");
        text << in_range << ":\n";

        return true;
    }

    case IR_CALL:
    case IR_CALL_INDIRECT:
    case IR_VCALL:
        return write_call(function, id);

    // a base is at the offset its layout gives in each class between the two.
    // The lowerer casts down only from a class to a class below it, and a class
    // is at offset 0 of a class deriving from it, so a downcast that moves is
    // refused, not written unproven
    case IR_UPCAST:
    case IR_DOWNCAST: {
        IrTypeId derived = opcode == IR_UPCAST ? inst.type : IrTypeId{inst.extra};
        IrTypeId base = opcode == IR_UPCAST ? IrTypeId{inst.extra} : inst.type;
        u64 offset = 0;

        for (IrTypeId at = derived; at.index != base.index;
             at = program->get_types()->get_aggregate(at)->base) {
            offset += layouts.get_layout(at)->base_offset;
        }

        if (opcode == IR_DOWNCAST && offset != 0) {
            return refuse("a downcast that moves the pointer");
        }

        load("rax", inst.a);

        if (offset != 0) {
            line("add rax, " + std::to_string(offset));
        }

        store_result(inst);

        return true;
    }

    case IR_BR:
        if (function.get(id).pool_count > 0) {
            return refuse("a block that takes arguments");
        }

        line("jmp " + block_label({inst.extra}));

        return true;

    case IR_COND_BR:
        load("rax", inst.a);
        line("test rax, rax");
        line("jne " + block_label({inst.extra}));
        line("jmp " + block_label({inst.b}));

        return true;

    case IR_RET:
        if (inst.a != 0 && is_float(inst.type)) {
            to_xmm(0, inst.a, inst.type);
        } else if (inst.a != 0) {
            load("rax", inst.a);
        }

        line("leave");
        line("ret");

        return true;

    default:
        return refuse(std::string("'") + opcode_info(opcode).name + "'");
    }
}

bool X8664Writer::write_binary(const IrInst& inst) {
    u32 width = width_of(inst.type);
    IrOpcode opcode = (IrOpcode) inst.opcode;

    if (opcode == IR_SDIV || opcode == IR_SREM || opcode == IR_UDIV
        || opcode == IR_UREM) {
        write_division(inst, width);

        return true;
    }

    if (opcode == IR_SHL || opcode == IR_LSHR || opcode == IR_ASHR) {
        write_shift(inst, width);

        return true;
    }

    load("rax", inst.a);
    load("rcx", inst.b);

    switch (opcode) {
    case IR_ADD:
        line("add rax, rcx");
        break;

    case IR_SUB:
        line("sub rax, rcx");
        break;

    case IR_MUL:
        line("imul rax, rcx");
        break;

    case IR_AND:
        line("and rax, rcx");
        break;

    case IR_OR:
        line("or rax, rcx");
        break;

    case IR_XOR:
        line("xor rax, rcx");
        break;

    default:
        break;
    }

    mask(width);
    store_result(inst);

    return true;
}

// Question 3: a zero divisor stops the program, and MIN / -1 is MIN, MIN % -1
// is 0, where the machine's 'idiv' would fault. Every width divides in 64 bits
void X8664Writer::write_division(const IrInst& inst, u32 width) {
    IrOpcode opcode = (IrOpcode) inst.opcode;
    bool sign = opcode == IR_SDIV || opcode == IR_SREM;
    bool remainder = opcode == IR_SREM || opcode == IR_UREM;

    load("rax", inst.a);
    load("rcx", inst.b);
    line("test rcx, rcx");
    line("je .Ldivision_by_zero");

    if (sign) {
        std::string divide = fresh_label();
        std::string end = fresh_label();

        widen("rax", width);
        widen("rcx", width);
        line("cmp rcx, -1");
        line("jne " + divide);

        if (remainder) {
            line("xor eax, eax");
        } else {
            line("neg rax");
        }

        line("jmp " + end);
        text << divide << ":\n";
        line("cqo");
        line("idiv rcx");

        if (remainder) {
            line("mov rax, rdx");
        }

        text << end << ":\n";
    } else {
        line("xor edx, edx");
        line("div rcx");

        if (remainder) {
            line("mov rax, rdx");
        }
    }

    mask(width);
    store_result(inst);
}

// Question 2: a count of the width or more gives the arithmetic result, where
// the machine would only read the count's low bits. In 64 bits a count from
// the width up to 63 gives it by itself, so only past 63 is there anything to do
void X8664Writer::write_shift(const IrInst& inst, u32 width) {
    IrOpcode opcode = (IrOpcode) inst.opcode;
    std::string in_range = fresh_label();

    load("rax", inst.a);
    load("rcx", inst.b);

    if (opcode == IR_ASHR) {
        widen("rax", width);
        line("cmp rcx, 63");
        line("jbe " + in_range);
        line("mov ecx, 63");
        text << in_range << ":\n";
        line("sar rax, cl");
    } else {
        std::string end = fresh_label();

        line("cmp rcx, 63");
        line("jbe " + in_range);
        line("xor eax, eax");
        line("jmp " + end);
        text << in_range << ":\n";
        line(opcode == IR_SHL ? "shl rax, cl" : "shr rax, cl");
        text << end << ":\n";
    }

    mask(width);
    store_result(inst);
}

void X8664Writer::write_comparison(const IrInst& inst, u32 width) {
    const char* set = "sete";
    bool sign = false;

    switch ((IrOpcode) inst.opcode) {
    case IR_NE:
        set = "setne";
        break;

    case IR_SLT:
        set = "setl";
        sign = true;
        break;

    case IR_SLE:
        set = "setle";
        sign = true;
        break;

    case IR_SGT:
        set = "setg";
        sign = true;
        break;

    case IR_SGE:
        set = "setge";
        sign = true;
        break;

    case IR_ULT:
        set = "setb";
        break;

    case IR_ULE:
        set = "setbe";
        break;

    case IR_UGT:
        set = "seta";
        break;

    case IR_UGE:
        set = "setae";
        break;

    default:
        break;
    }

    load("rax", inst.a);
    load("rcx", inst.b);

    if (sign) {
        widen("rax", width);
        widen("rcx", width);
    }

    line("cmp rax, rcx");
    line(std::string(set) + " al");
    line("movzx eax, al");
    store_result(inst);
}

// the stack's arguments first, the last of them pushed first, and then the
// registers, so that nothing loading one is in the way of another. A call
// through a value or a vtable finds its callee last, in r11, which no argument
// uses: a vtable is at the receiver's offset 0, and the receiver is the first
// argument
bool X8664Writer::write_call(IrFunction& function, IrInstId id) {
    const IrInst& inst = function.get(id);
    IrOpcode opcode = (IrOpcode) inst.opcode;
    std::vector<u32> arguments = function.pool_of(id);
    std::vector<u32> stacked;
    std::vector<std::pair<u32, u32>> whole;
    std::vector<std::pair<u32, u32>> floats;

    // each kind takes its own registers in turn, as the parameters do
    for (u32 argument : arguments) {
        bool real = is_float(function.get(IrValueId{argument}).type);

        if (real && floats.size() < FLOATS_IN_REGISTERS) {
            floats.push_back({(u32) floats.size(), argument});
        } else if (!real && whole.size() < ARGUMENTS_IN_REGISTERS) {
            whole.push_back({(u32) whole.size(), argument});
        } else {
            stacked.push_back(argument);
        }
    }

    for (u32 i = (u32) stacked.size(); i > 0; i--) {
        load("rax", stacked[i - 1]);
        line("push rax");
    }

    // the floats go through rax, which is no argument's
    for (const std::pair<u32, u32>& one : floats) {
        to_xmm(one.first, one.second, function.get(IrValueId{one.second}).type);
    }

    for (const std::pair<u32, u32>& one : whole) {
        load(ARGUMENTS[one.first], one.second);
    }

    u32 on_stack = (u32) stacked.size();

    if (opcode == IR_CALL) {
        line("call " + quoted(program->get_object({inst.extra}).name));
    } else if (opcode == IR_CALL_INDIRECT) {
        load("r11", inst.a);
        line("call r11");
    } else {
        line("mov r11, qword ptr [rdi]");
        line("call qword ptr [r11 + " + std::to_string(inst.extra * 8) + "]");
    }

    if (on_stack > 0) {
        line("add rsp, " + std::to_string(on_stack * 8));
    }

    if (inst.result.index != 0 && is_float(function.get(inst.result).type)) {
        from_xmm(0, function.get(inst.result).type);
    }

    store_result(inst);

    return true;
}

void X8664Writer::to_xmm(u32 xmm, u32 value, IrTypeId type) {
    std::string reg = "xmm" + std::to_string(xmm);

    load("rax", value);
    line(width_of(type) == 32 ? "movd " + reg + ", eax" : "movq " + reg + ", rax");
}

// into rax, zero extended as a value is held
void X8664Writer::from_xmm(u32 xmm, IrTypeId type) {
    std::string reg = "xmm" + std::to_string(xmm);

    line(width_of(type) == 32 ? "movd eax, " + reg : "movq rax, " + reg);
}

// in the float's own width, as the interpreter and C++ compute it
void X8664Writer::write_float_binary(const IrInst& inst) {
    bool narrow = width_of(inst.type) == 32;
    const char* name = "add";

    switch ((IrOpcode) inst.opcode) {
    case IR_FSUB:
        name = "sub";
        break;

    case IR_FMUL:
        name = "mul";
        break;

    case IR_FDIV:
        name = "div";
        break;

    default:
        break;
    }

    to_xmm(0, inst.a, inst.type);
    to_xmm(1, inst.b, inst.type);
    line(std::string(name) + (narrow ? "ss" : "sd") + " xmm0, xmm1");
    from_xmm(0, inst.type);
    store_result(inst);
}

// IEEE: an ordered comparison with a NaN is false, and '!=' true. 'ucomis'
// says unordered with ZF, PF and CF all set, so '<' and '<=' ask the other way
// round, where CF set means false; '==' needs PF clear, and '!=' takes PF set
void X8664Writer::write_float_comparison(const IrInst& inst) {
    const char* compare = width_of(inst.type) == 32 ? "ucomiss" : "ucomisd";
    IrOpcode opcode = (IrOpcode) inst.opcode;

    to_xmm(0, inst.a, inst.type);
    to_xmm(1, inst.b, inst.type);

    switch (opcode) {
    case IR_FEQ:
        line(std::string(compare) + " xmm0, xmm1");
        line("sete al");
        line("setnp cl");
        line("and al, cl");
        break;

    case IR_FNE:
        line(std::string(compare) + " xmm0, xmm1");
        line("setne al");
        line("setp cl");
        line("or al, cl");
        break;

    case IR_FLT:
        line(std::string(compare) + " xmm1, xmm0");
        line("seta al");
        break;

    case IR_FLE:
        line(std::string(compare) + " xmm1, xmm0");
        line("setae al");
        break;

    case IR_FGT:
        line(std::string(compare) + " xmm0, xmm1");
        line("seta al");
        break;

    default:
        line(std::string(compare) + " xmm0, xmm1");
        line("setae al");
        break;
    }

    line("movzx eax, al");
    store_result(inst);
}

void X8664Writer::write_float_conversion(IrFunction& function,
                                         const IrInst& inst) {
    IrOpcode opcode = (IrOpcode) inst.opcode;
    IrTypeId from = function.get(IrValueId{inst.a}).type;
    u32 source = width_of(from);
    u32 width = width_of(inst.type);
    bool narrow_to = width == 32;

    switch (opcode) {
    case IR_FPEXT:
        to_xmm(0, inst.a, from);
        line("cvtss2sd xmm0, xmm0");
        break;

    case IR_FPTRUNC:
        to_xmm(0, inst.a, from);
        line("cvtsd2ss xmm0, xmm0");
        break;

    case IR_SITOFP:
        load("rax", inst.a);
        widen("rax", source);
        line(std::string(narrow_to ? "cvtsi2ss" : "cvtsi2sd") + " xmm0, rax");
        break;

    // below 64 bits a whole number fits a signed one. At 64 the top bit set
    // is halved first, keeping the bit it drops so that it still rounds as
    // the whole number would, and doubled after
    case IR_UITOFP: {
        const char* convert = narrow_to ? "cvtsi2ss" : "cvtsi2sd";

        load("rax", inst.a);

        if (source < 64) {
            line(std::string(convert) + " xmm0, rax");
            break;
        }

        std::string big = fresh_label();
        std::string end = fresh_label();

        line("test rax, rax");
        line("js " + big);
        line(std::string(convert) + " xmm0, rax");
        line("jmp " + end);
        text << big << ":\n";
        line("mov rcx, rax");
        line("shr rcx, 1");
        line("and eax, 1");
        line("or rcx, rax");
        line(std::string(convert) + " xmm0, rcx");
        line(narrow_to ? "addss xmm0, xmm0" : "addsd xmm0, xmm0");
        text << end << ":\n";
        break;
    }

    // Hadley, 2026-10-20: it fits when its whole part does, above one less
    // than the lowest and below one more than the highest, the bounds worked
    // out in doubles as the other two paths do; a NaN is neither
    default: {
        bool sign = opcode == IR_FPTOSI;
        double low = sign ? -std::ldexp(1.0, width - 1) : 0.0;
        double high = sign ? std::ldexp(1.0, width - 1) : std::ldexp(1.0, width);

        to_xmm(0, inst.a, from);

        if (source == 32) {
            line("cvtss2sd xmm0, xmm0");
        }

        line("mov rax, " + double_bits(low - 1.0));
        line("movq xmm1, rax");
        line("ucomisd xmm0, xmm1");
        line("jbe .Lfloat_does_not_fit");
        line("mov rax, " + double_bits(high));
        line("movq xmm1, rax");
        line("ucomisd xmm1, xmm0");
        line("jbe .Lfloat_does_not_fit");

        // past the top bit, 2^63 taken off first and its bit put back after
        if (!sign && width == 64) {
            std::string small = fresh_label();
            std::string end = fresh_label();

            line("mov rax, " + double_bits(std::ldexp(1.0, 63)));
            line("movq xmm1, rax");
            line("ucomisd xmm0, xmm1");
            line("jb " + small);
            line("subsd xmm0, xmm1");
            line("cvttsd2si rax, xmm0");
            line("mov rcx, 0x8000000000000000");
            line("xor rax, rcx");
            line("jmp " + end);
            text << small << ":\n";
            line("cvttsd2si rax, xmm0");
            text << end << ":\n";
        } else {
            line("cvttsd2si rax, xmm0");
        }

        mask(width);
        store_result(inst);

        return;
    }
    }

    from_xmm(0, inst.type);
    store_result(inst);
}
