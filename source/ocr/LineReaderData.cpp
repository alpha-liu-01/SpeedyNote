// ============================================================================
// The file of LineReader, as a part of the program
// ============================================================================
// The assembler puts it there as it is. As a Qt resource it would be 50 MB of source code.
// Like the program itself, the system only reads those parts from the disk that are used.
// ============================================================================

#if defined(__APPLE__)
#define SN_SECTION ".const_data\n"
#define SN_NAME "_sn_reader"
#elif defined(_WIN32)
#define SN_SECTION ".section .rdata,\"dr\"\n"
#if defined(__i386__)
#define SN_NAME "_sn_reader"
#else
#define SN_NAME "sn_reader"
#endif
#elif defined(__arm__)
#define SN_SECTION ".section .rodata.sn_reader,\"a\",%progbits\n"
#define SN_NAME "sn_reader"
#else
#define SN_SECTION ".section .rodata.sn_reader,\"a\",@progbits\n"
#define SN_NAME "sn_reader"
#endif

__asm__(SN_SECTION
        ".globl " SN_NAME "_begin\n"
        ".globl " SN_NAME "_end\n"
        ".balign 64\n" SN_NAME "_begin:\n"
        ".incbin \"" SPEEDYNOTE_READER_FILE "\"\n" SN_NAME "_end:\n"
        ".byte 0\n"
        ".text\n");
