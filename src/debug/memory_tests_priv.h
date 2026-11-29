/* Private definitions of the memory_tests sources: rodata addresses, tables and small helpers. */
#ifndef GDL_MEMORY_TESTS_PRIV_H
#define GDL_MEMORY_TESTS_PRIV_H
#include "debug/memory_tests.h"
#include "debug/selftest_menu.h"
#include "libc/gdl_libc.h"
#include "os/gdl_os.h"
#include "engine/gdl_engine.h"

#define I32(a) GVAR(int32_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define S16(a) GVAR(int16_t, (a))
#define U16(a) GVAR(uint16_t, (a))
#define S8(a) GVAR(int8_t, (a))
#define U8(a) GVAR(uint8_t, (a))

#define S_ERASES_BRAM 0x8014C07Cu       /* "THIS TEST COMPLETELY ERASES THE BRAM" */
#define S_ARE_YOU_SURE 0x8014C0A4u      /* "ARE YOU SURE YOU WANT TO DO THIS?" */
#define S_IF_SO 0x8014C0C8u             /* "If so, " */
#define S_PRESS_AND_HOLD_P1 0x8014B528u /* "Press and hold P1 START or TEST" */
#define S_TIME_TO_CHANGE 0x8014C0D0u    /* "Time to change your mind: " */
#define S_TO_LOOP 0x8014C0ECu           /* "to make test LOOP" */
#define S_LOOPING 0x8014C100u           /* "(LOOPING)" */
#define S_FAILED_DURING 0x8014C10Cu     /* "Failed during:" */
#define S_TO_HOLD_DISPLAY 0x8014C11Cu   /* "To hold display," */
#define S_TO_STOP_LOOPING 0x8014C130u   /* "To stop looping," */
#define S_PRESS_P1 0x8014B510u          /* "Press P1 START or TEST" */
#define S_PRESS_P2 0x8014B4D0u          /* "Press P2 START or CREDIT" */
#define S_HOLD_P2 0x8014B4ECu           /* "Press and hold P2 START or CREDIT" */
#define S_USE_JOYSTICK 0x8014B568u      /* "Use Joystick" */
#define S_TO_RETURN_TO_MENU 0x8014B578u /* "to return to menu" */
#define S_TO_SAVE 0x8014B58Cu           /* "to SAVE setting and exit" */
#define S_TO_RESTORE 0x8014B5A8u        /* "to RESTORE old Setting" */
#define S_DUMP_ADDR 0x8014C33Cu         /* "Addr" */
#define S_DUMP_HDR1 0x8014C344u         /* "    +0 +1 +2 +3 +4 +5 +6 +7" */
#define S_DUMP_HDR2 0x8014C360u         /* " +8 +9 +A +B +C +D +E +F" */
#define S_DUMP_3 0x8014C37Cu            /* "   " */
#define S_DUMP_PLUS 0x8014C380u         /* " +" */
#define S_DUMP_4PLUS 0x8014C384u        /* "    +" */
#define S_DUMP_4 0x8014C38Cu            /* "    " */
#define S_SPACE 0x8014C394u             /* " " */
#define S_TO_START_TEST 0x8014C550u     /* "To start test," */
#define S_ERRORS 0x8014C570u            /* " ERRORS" */
#define S_TEST_COUNT 0x8014C578u        /* " TEST COUNT:" */
#define S_ERROR_COUNT 0x8014C588u       /* "ERROR COUNT:" */
#define W_PASS_LETTERS 0x8014C56Cu      /* word: pointer to the pass letters "FFBBFBFBF" */
#define S_TEST_NO 0x8014C59Cu           /* "TEST #  : " */
#define S_ADDRESS 0x8014C5A8u           /* "ADDRESS : " */
#define S_EXPECTED 0x8014C5B4u          /* "EXPECTED: " */
#define S_GOT 0x8014C5C0u               /* "GOT     : " */
#define S_MORE_ABOVE 0x8014C960u        /* "MORE ABOVE" */
#define S_MORE_BELOW 0x8014C96Cu        /* "MORE BELOW" */
#define S_TO_CHANGE_SETTINGS 0x8014C978u /* "To change settings" */
#define S_TO_CHANGE_VALUE 0x8014C98Cu   /* "To change value" */
#define S_TO_SELECT_OPTION 0x8014C99Cu  /* "To select option," */
#define S_OR_TO_SELECT 0x8014C9B0u      /* "Or to select," */
#define S_U13 0x8014CDFCu               /* "U13" */
#define S_DASHES 0x8014CE00u            /* "---" */
#define S_U12 0x8014CE04u               /* "U12" */
#define S_DIP_ON 0x8014CE08u            /* mark of a closed switch */
#define S_DIP_OFF 0x8014CE0Cu           /* mark of an open switch */
#define S_DIP_SEP 0x8014CE10u           /* " - " */
#define T_BRAM_OPTIONS 0x8014C144u      /* option records of the BRAM menu (3: two options and the terminator) */
#define T_DUMP_OPTIONS 0x8014C1DCu      /* option records of the memory dump menu (6: five options and the terminator) */
#define T_RAM_OPTIONS 0x8014C4A0u       /* option records of the RAM test menu (4: three options and the terminator) */
#define T_SCOPE_OPTIONS 0x8014C6C8u     /* option records of the scope loop menu */
#define T_DUMP_SETTERS 0x8014C328u      /* 5 code pointers: option setters of the dump menu */
#define T_SCOPE_SETTERS 0x8014C830u     /* 5 code pointers: option setters of the scope loop menu */
#define T_MEMTEST_MENU 0x8014C398u      /* the "MEMORY TESTS" menu (records of 0x18 bytes) */
#define T_SCOPE_MENU 0x8014C640u        /* the "SCOPE LOOPS" menu (records of 12 bytes) */
#define T_CHOICE_ERRORS 0x8014C8B4u     /* 6 pointers to the menu error texts */
#define T_DIP_TABLE 0x8014CB40u         /* 16 triples {mask, text when clear, text when set} */
#define T_DIP_RUN_TEXTS 0x8014CD80u     /* pointers: "Run game", ... (switch pair 1) */
#define T_DIP_RES_TEXTS 0x8014CD34u     /* pointers: "Standard resolution (512x256)", ... (pair 9) */
#define T_FAIL_STEPS 0x80000254u        /* pointers to the names of the BRAM test's steps (a table in the boot area) */
#define FN_MEM_PROGRESS 0x800E3624u     /* StMemTestProgress: called through the guest address (the verification replaces it by a fault injector) */
#define W_KEEPALIVE 0xA4207000u         /* write-only keep-alive register the long loops poke */

/* index of an option record (exact for multiples of 0x28 bytes: the compiler's reciprocal multiplication) */
static inline int32_t opt_idx(gaddr opts, gaddr rec) { return (int32_t)((rec - opts) * 0xCCCCCCCDu) >> 3; }
static inline int32_t opt_idx_neg(gaddr opts, gaddr rec) { return (int32_t)((opts - rec) * 0xCCCCCCCDu) >> 3; }

/* copies option records (10 words) from `src` to `dst` up to and including the terminator (a record whose label is 0) */
static inline void opt_copy(gaddr dst, gaddr src)
{
    uint32_t w;

    do {
        for (w = 0; w < 10; w++)
            U32(dst + 4 * w) = U32(src + 4 * w);
        dst += OPT_STRIDE;
        src += OPT_STRIDE;
    } while (U32(dst - OPT_STRIDE) != 0);
}


#endif
