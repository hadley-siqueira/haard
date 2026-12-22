#ifndef HAARD_TYPE_TABLE_H
#define HAARD_TYPE_TABLE_H

#include <haard/haard.h>
#include <map>
#include <deque>
#include <vector>

namespace haard {
    const u32 INVALID_TYPE = 0;

    // an array written with no length: 'T[]', which is its own type and not
    // 'T[0]'
    const u32 NO_LENGTH = 0xffffffff;

    typedef enum TypeKind {
        TYPE_NONE,
        TYPE_BUILTIN,
        TYPE_NAMED,
        TYPE_GENERIC,
        TYPE_POINTER,
        TYPE_REFERENCE,

        // 'T&&', Hadley 2026-09-02 (record 0016) and 2026-09-30: C++'s
        // rvalue reference, what '&&x' gives and what a move 'init' takes.
        // A kind of its own and never a reference to a reference
        TYPE_MOVE_REFERENCE,
        TYPE_ARRAY,

        // TYPE_LIST and TYPE_HASH were here until 2026-09-10. '[T]' and
        // '{K: V}' are written form for a class of the standard library
        // (record 0022) and record 0057 finally lowered them, so nothing
        // builds a structural one any more -- and nothing ever emitted one,
        // which is what they had been all along: a shape with no back end
        TYPE_TUPLE,
        TYPE_FUNCTION,
    } TypeKind;

    // The thirteen the grammar knows, in the order the constructor seeds them,
    // so a builtin holds the same index in every module and the commonest
    // comparison in the language crosses a module boundary untranslated
    typedef enum BuiltinType {
        BUILTIN_U8, BUILTIN_U16, BUILTIN_U32, BUILTIN_U64,
        BUILTIN_I8, BUILTIN_I16, BUILTIN_I32, BUILTIN_I64,

        // Record 0050. Two whole numbers the width of a pointer: 'isize' is
        // signed and 'usize' is not. Named after Rust's pair, and not 'size'
        // and 'usize', because 'size' is the field name of String, List, Hash
        // and Array -- a keyword there would have cost 727 renames in this
        // repository and broken every program that ever wrote one. They sit with the integers because
        // three checks in the compiler ask 'is this a whole number' by
        // comparing against the last of them -- see is_a_whole_number below,
        // which is where that question lives now
        BUILTIN_ISIZE, BUILTIN_USIZE,

        BUILTIN_F32, BUILTIN_F64,
        BUILTIN_BOOL, BUILTIN_VOID, BUILTIN_CHAR,

        // Record 0041. A symbol is an interned name: one entry in a table the
        // emitter builds, and every ':foo' of the program is the pointer to
        // it. So it is a builtin like any other here -- what makes it a
        // symbol and not a 'char*' is that it has its own kind, which is what
        // keeps ':foo' and "foo" from comparing at all
        BUILTIN_SYMBOL,
        BUILTIN_COUNT,
    } BuiltinType;

    // Whether a builtin holds a whole number. Written as a function because
    // it used to be written as 'which <= BUILTIN_I64' in three places, and
    // record 0050 added two integers that would have had to go before i64 in
    // the enum to keep those three right -- a position standing in for a
    // meaning, which is the shape that breaks the next time anyone adds one
    inline bool is_a_whole_number(BuiltinType which) {
        return which <= BUILTIN_USIZE;
    }

    // Whether that whole number is signed. Record 0057 asks it twice: '//'
    // floors, which C++'s '/' already does when neither side can be negative,
    // and '>>>' fills with zeroes, which C++'s '>>' already does over an
    // unsigned. 'char' is not one of these -- it is the language's own type
    // and not a stand-in for i8
    inline bool is_signed(BuiltinType which) {
        return (which >= BUILTIN_I8 && which <= BUILTIN_I64)
               || which == BUILTIN_ISIZE;
    }

    // the widest value a whole number holds, 0 for a builtin that is not one
    u64 largest_of(BuiltinType which);

    // how many bits a whole number or a char has. The two as wide as a pointer
    // are 64 wherever Haard emits today, as 'largest_of' already takes them to be
    inline u32 bits_of(BuiltinType which) {
        switch (which) {
        case BUILTIN_U8: case BUILTIN_I8: case BUILTIN_CHAR: return 8;
        case BUILTIN_U16: case BUILTIN_I16: return 16;
        case BUILTIN_U32: case BUILTIN_I32: return 32;
        default: return 64;
        }
    }

    struct Type {
        u8 kind;

        // the builtin's code, the CANDIDATE of a named or generic type, or
        // an array's length -- as a value and not as the expression node that
        // wrote it, or two '10's would be two types.
        //
        // A candidate and not a symbol: a symbol is a name and may hold
        // several declarations, and a type means one of them
        u32 subject;

        // which module 'subject' belongs to, for a named type. Record 0013
        // made the (module, symbol) pair transient for symbols; a type is
        // structural and has to write it down
        u32 module;

        u32 first_argument;
        u16 argument_count;
    };

    // The types of one module, each written once, per record 0016.
    //
    // The arguments live in a pool and not in a sibling chain, which is the one
    // place this family breaks the Ast's idiom on purpose: a node of a linked
    // list can only be in one chain, so '(i32, f32)' built twice would produce
    // two chains at two indices and the deduplication would fail exactly where
    // it is the point. A contiguous run compares as a unit.
    //
    // Index 0 is the sentinel, as everywhere else, and reads as 'no type'
    class TypeTable {
        public:
            TypeTable();

        public:
            u32 builtin(BuiltinType which);

            u32 pointer(u32 type);
            u32 reference(u32 type);
            u32 move_reference(u32 type);

            // length is NO_LENGTH for 'T[]'
            u32 array(u32 type, u32 length);

            u32 tuple(const std::vector<u32>& elements);

            // the return type is the last argument. Record 0012 keeps it out
            // of what distinguishes two overloads, so resolution reads every
            // argument but the last one
            u32 function(const std::vector<u32>& parameters, u32 result);

            u32 named(u32 module, u32 candidate,
                      const std::vector<u32>& arguments);
            u32 generic(u32 module, u32 candidate);

        public:
            // What a reference names, and the type itself when it is not
            // one. Record 0018 amended 2026-09-06: **a reference IS the
            // thing it names**, which is C++'s semantics and the only one
            // that makes a 'T&' worth giving back from a function.
            //
            // Anywhere a *value* is what matters -- an operand, a subscript,
            // the target of an assignment -- this is what the type is.
            // Whether the read is allowed is a different question and belongs
            // to Coercion, because reading a reference is a **copy** and
            // record 0031 has something to say about those
            u32 value_of(u32 index);

            Type* get_type(u32 index);
            u32 get_argument(u32 index);
            u32 get_count();

            // the arguments of a type, copied out for a caller that wants them
            // as a list rather than as a run
            std::vector<u32> get_arguments(u32 index);

        private:
            u32 intern(TypeKind kind, u32 subject, u32 module,
                       const std::vector<u32>& arguments);

            bool same(u32 index, TypeKind kind, u32 subject, u32 module,
                      const std::vector<u32>& arguments);

        private:
            // a deque, because it never moves what it holds: a 'Type*' is
            // read after other types were interned, all over the type phase
            std::deque<Type> types;
            std::vector<u32> pool;

            // the hash of an entry, back to the entries carrying it. Built
            // while interning and never written down: it says nothing the
            // entries do not
            std::map<u32, std::vector<u32>> by_hash;
    };
}

#endif
