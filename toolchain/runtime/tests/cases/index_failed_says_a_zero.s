# A zero has one digit, and not none.
main:
    xor edi, edi
    xor esi, esi
    call __index_failed
    ud2
