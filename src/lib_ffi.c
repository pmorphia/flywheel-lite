/* The ffi module: loading shared libraries at run time and calling their C functions, as the
 * Flywheel compiler's ffi does (runtime/ffi.inc there). Arguments are of integer class (int,
 * bool, pointer, string) or floating class (double, float). System V x86-64 and AArch64 pass the
 * two classes in separate registers, in order, so every call goes through one prototype with the
 * integer-class arguments first; Windows x64 assigns the first four by position, so the call
 * picks one of 16 prototypes. A float travels as a double whose low 32 bits hold its bits. */
#include "lite.h"
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#define NATIVE(name) static bool name(VM *vm, int argc, Value *args, Value *out)

static Value ffi_str(VM *vm, const char *s) { return val_obj(str_copy(vm, s, strlen(s))); }

/* i 64-bit int, w 32-bit int, b bool, p pointer, s string, d double, f float, v void. */
static char ffi_kind(const char *text, size_t n) {
    char t[64];
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < sizeof t; i++)
        if (text[i] != ' ')
            t[k++] = text[i];
    t[k] = 0;
    static const char *names[][2] = {
        {"int", "i"},    {"long", "i"},    {"int64", "i"},  {"i64", "i"},     {"size_t", "i"},  {"uint64", "i"},
        {"u64", "i"},    {"int32", "w"},   {"i32", "w"},    {"uint32", "w"},  {"u32", "w"},     {"short", "w"},
        {"char", "w"},   {"unsigned", "w"}, {"int16", "w"}, {"int8", "w"},    {"uint8", "w"},   {"uint16", "w"},
        {"bool", "b"},   {"pointer", "p"}, {"ptr", "p"},    {"handle", "p"},  {"string", "s"},  {"char*", "s"},
        {"constchar*", "s"}, {"double", "d"}, {"f64", "d"}, {"float", "f"},   {"f32", "f"},     {"void", "v"}};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(t, names[i][0]))
            return names[i][1][0];
    return strchr(t, '*') ? 'p' : 0;
}
/* The kind of one parameter, which may be named: "double x", "const char *name". */
static char ffi_param(const char *text, size_t n) {
    while (n && text[n - 1] == ' ')
        n--;
    while (n && *text == ' ')
        text++, n--;
    size_t stem = n;
    while (stem && (isalnum((unsigned char)text[stem - 1]) || text[stem - 1] == '_'))
        stem--;
    if (stem && (text[stem - 1] == ' ' || text[stem - 1] == '*')) {
        char k = ffi_kind(text, stem);
        if (k)
            return k;
    }
    return ffi_kind(text, n);
}

#if UINTPTR_MAX != 0xffffffffffffffffu
static bool ffi_invoke(VM *vm, void *f, char result, const char *kinds, const uint64_t *slots, uint64_t *out) {
    (void)f, (void)result, (void)kinds, (void)slots, (void)out;
    return vm_throw(vm, "RuntimeError", "ffi needs a 64-bit build");
}
#elif defined(_WIN32)
typedef int64_t I;
typedef double D;
static double bits_double(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }
#define WIN_CASE(M, T0, T1, T2, T3)                                                                          \
    case M: {                                                                                                \
        if (floating) {                                                                                      \
            double (*fn)(T0, T1, T2, T3, I, I, I, I, I, I, I, I) = (double (*)(T0, T1, T2, T3, I, I, I, I, I, I, I, I))f; \
            double r = fn((T0)ARG(0, T0), (T1)ARG(1, T1), (T2)ARG(2, T2), (T3)ARG(3, T3), (I)s[4], (I)s[5], (I)s[6], \
                          (I)s[7], (I)s[8], (I)s[9], (I)s[10], (I)s[11]);                                     \
            memcpy(out, &r, 8);                                                                              \
        } else {                                                                                             \
            I (*fn)(T0, T1, T2, T3, I, I, I, I, I, I, I, I) = (I (*)(T0, T1, T2, T3, I, I, I, I, I, I, I, I))f; \
            *out = (uint64_t)fn((T0)ARG(0, T0), (T1)ARG(1, T1), (T2)ARG(2, T2), (T3)ARG(3, T3), (I)s[4], (I)s[5],  \
                                (I)s[6], (I)s[7], (I)s[8], (I)s[9], (I)s[10], (I)s[11]);                      \
        }                                                                                                    \
        break;                                                                                               \
    }
#define ARG(n, T) (sizeof(T) == 8 && (T)0.5 != 0 ? (T)bits_double(s[n]) : (T)(I)s[n])
static bool ffi_invoke(VM *vm, void *f, char result, const char *kinds, const uint64_t *slots, uint64_t *out) {
    (void)vm;
    uint64_t s[12] = {0};
    int mask = 0;
    for (int i = 0; kinds[i]; i++) {
        s[i] = slots[i];
        if (i < 4 && (kinds[i] == 'd' || kinds[i] == 'f'))
            mask |= 1 << i;
    }
    bool floating = result == 'd' || result == 'f';
    switch (mask) {
        WIN_CASE(0, I, I, I, I) WIN_CASE(1, D, I, I, I) WIN_CASE(2, I, D, I, I) WIN_CASE(3, D, D, I, I)
        WIN_CASE(4, I, I, D, I) WIN_CASE(5, D, I, D, I) WIN_CASE(6, I, D, D, I) WIN_CASE(7, D, D, D, I)
        WIN_CASE(8, I, I, I, D) WIN_CASE(9, D, I, I, D) WIN_CASE(10, I, D, I, D) WIN_CASE(11, D, D, I, D)
        WIN_CASE(12, I, I, D, D) WIN_CASE(13, D, I, D, D) WIN_CASE(14, I, D, D, D) WIN_CASE(15, D, D, D, D)
    }
    return true;
}
#else
typedef int64_t I;
typedef double D;
static bool ffi_invoke(VM *vm, void *f, char result, const char *kinds, const uint64_t *slots, uint64_t *out) {
#if defined(__x86_64__)
    const int integer_registers = 6;
#else
    const int integer_registers = 8;
#endif
    int64_t ints[8] = {0};
    double floats[8] = {0};
    int ni = 0, nf = 0;
    for (int i = 0; kinds[i]; i++) {
        if (kinds[i] == 'd' || kinds[i] == 'f') {
            if (nf == 8)
                return vm_throw(vm, "ValueError", "ffi calls take at most 8 floating-point arguments");
            memcpy(&floats[nf++], &slots[i], 8);
        } else {
            if (ni == integer_registers)
                return vm_throw(vm, "ValueError", "ffi calls take at most %d integer, pointer, or string arguments here",
                                integer_registers);
            ints[ni++] = (int64_t)slots[i];
        }
    }
    if (result == 'd' || result == 'f') {
        D (*fn)(I, I, I, I, I, I, I, I, D, D, D, D, D, D, D, D) = (D (*)(I, I, I, I, I, I, I, I, D, D, D, D, D, D, D, D))f;
        double r = fn(ints[0], ints[1], ints[2], ints[3], ints[4], ints[5], ints[6], ints[7], floats[0], floats[1],
                      floats[2], floats[3], floats[4], floats[5], floats[6], floats[7]);
        memcpy(out, &r, 8);
    } else {
        I (*fn)(I, I, I, I, I, I, I, I, D, D, D, D, D, D, D, D) = (I (*)(I, I, I, I, I, I, I, I, D, D, D, D, D, D, D, D))f;
        *out = (uint64_t)fn(ints[0], ints[1], ints[2], ints[3], ints[4], ints[5], ints[6], ints[7], floats[0], floats[1],
                            floats[2], floats[3], floats[4], floats[5], floats[6], floats[7]);
    }
    return true;
}
#endif

static bool int_arg(VM *vm, Value v, int64_t *out, const char *fn) {
    if (IS_INT(v)) {
        *out = v.as.i;
        return true;
    }
    return vm_throw(vm, "TypeError", "%s expects an int", fn);
}

NATIVE(ffi_open) {
    (void)argc;
    if (!IS_STRING(args[0]))
        return vm_throw(vm, "TypeError", "ffi.open expects a library name");
    const char *name = AS_CSTR(args[0]);
#ifdef _WIN32
    if (!*name) {
        *out = val_int((int64_t)(intptr_t)GetModuleHandleW(NULL));
        return true;
    }
    char candidate[1024];
    const char *forms[] = {"%s", "%s.dll", "lib%s.dll"};
    for (int i = 0; i < 3; i++) {
        snprintf(candidate, sizeof candidate, forms[i], name);
        HMODULE h = LoadLibraryA(candidate);
        if (h) {
            *out = val_int((int64_t)(intptr_t)h);
            return true;
        }
    }
    return vm_throw(vm, "RuntimeError", "cannot load library '%s' (Windows error %lu)", name, (unsigned long)GetLastError());
#else
    if (!*name) {
        *out = val_int((int64_t)(intptr_t)dlopen(NULL, RTLD_NOW));
        return true;
    }
    char candidate[1024], first[512] = "";
    bool bare = !strchr(name, '/') && !strstr(name, ".so") && !strstr(name, ".dylib");
    for (int i = -1; i < (bare ? 12 : 0); i++) {
        if (i == -1)
            snprintf(candidate, sizeof candidate, "%s", name);
#ifdef __APPLE__
        else if (i == 0)
            snprintf(candidate, sizeof candidate, "lib%s.dylib", name);
        else if (i == 1)
            snprintf(candidate, sizeof candidate, "%s.framework/%s", name, name);
        else
            break;
#else
        else if (i == 0)
            snprintf(candidate, sizeof candidate, "lib%s.so", name);
        else
            snprintf(candidate, sizeof candidate, "lib%s.so.%d", name, i - 1);
#endif
        void *h = dlopen(candidate, RTLD_NOW | RTLD_GLOBAL);
        if (h) {
            *out = val_int((int64_t)(intptr_t)h);
            return true;
        }
        const char *why = dlerror();
        if (!first[0] && why)
            snprintf(first, sizeof first, "%s", why);
    }
    return vm_throw(vm, "RuntimeError", "cannot load library '%s': %s", name, first);
#endif
}
NATIVE(ffi_symbol) {
    (void)argc;
    int64_t lib = 0;
    if (!int_arg(vm, args[0], &lib, "ffi.symbol"))
        return false;
    if (!IS_STRING(args[1]))
        return vm_throw(vm, "TypeError", "ffi.symbol expects a symbol name");
    if (!lib)
        return vm_throw(vm, "ValueError", "ffi.symbol needs a library from ffi.open");
#ifdef _WIN32
    void *address = (void *)GetProcAddress((HMODULE)(intptr_t)lib, AS_CSTR(args[1]));
#else
    void *address = dlsym((void *)(intptr_t)lib, AS_CSTR(args[1]));
#endif
    if (!address)
        return vm_throw(vm, "RuntimeError", "symbol '%s' not found in the library", AS_CSTR(args[1]));
    *out = val_int((int64_t)(intptr_t)address);
    return true;
}
NATIVE(ffi_close) {
    (void)argc;
    int64_t lib = 0;
    if (!int_arg(vm, args[0], &lib, "ffi.close"))
        return false;
#ifdef _WIN32
    if (lib)
        FreeLibrary((HMODULE)(intptr_t)lib);
#else
    if (lib)
        dlclose((void *)(intptr_t)lib);
#endif
    *out = val_null();
    return true;
}
NATIVE(ffi_string) {
    (void)argc;
    int64_t address = 0;
    if (!int_arg(vm, args[0], &address, "ffi.string"))
        return false;
    *out = ffi_str(vm, address ? (const char *)(intptr_t)address : "");
    return true;
}
NATIVE(ffi_call) {
    int64_t function = 0;
    if (!int_arg(vm, args[0], &function, "ffi.call"))
        return false;
    if (!function)
        return vm_throw(vm, "ValueError", "ffi.call needs a function address from ffi.symbol");
    if (!IS_STRING(args[1]))
        return vm_throw(vm, "TypeError", "ffi.call expects a signature such as \"double(double)\"");
    const char *sig = AS_CSTR(args[1]);
    const char *open = strchr(sig, '(');
    char result = ffi_kind(sig, open ? (size_t)(open - sig) : strlen(sig));
    if (!result)
        return vm_throw(vm, "ValueError", "unknown result type in ffi signature '%s'", sig);
    char kinds[16];
    int n = 0, given = argc - 2;
    if (open) {
        const char *close = strrchr(sig, ')');
        if (!close || close < open)
            return vm_throw(vm, "ValueError", "ffi signature '%s' is missing ')'", sig);
        const char *p = open + 1;
        while (p < close) {
            const char *comma = memchr(p, ',', (size_t)(close - p));
            const char *end = comma ? comma : close;
            size_t len = (size_t)(end - p);
            bool empty = true;
            for (size_t i = 0; i < len; i++)
                empty = empty && p[i] == ' ';
            if (!empty && !(len >= 4 && ffi_kind(p, len) == 'v')) {
                char k = ffi_param(p, len);
                if (!k || k == 'v' || n >= 12)
                    return vm_throw(vm, "ValueError", n >= 12 ? "ffi.call takes at most 12 arguments"
                                                              : "unknown parameter type in ffi signature '%s'", sig);
                kinds[n++] = k;
            }
            p = end + 1;
        }
        if (n != given)
            return vm_throw(vm, "ValueError", "ffi signature '%s' has %d parameter(s), but %d argument(s) follow it", sig, n,
                            given);
    } else {
        if (given > 12)
            return vm_throw(vm, "ValueError", "ffi.call takes at most 12 arguments");
        for (int i = 0; i < given; i++) {
            Value v = args[i + 2];
            kinds[n++] = IS_DOUBLE(v) ? 'd' : IS_BOOL(v) ? 'b' : IS_STRING(v) ? 's' : IS_INT(v) ? 'i' : 0;
            if (!kinds[n - 1])
                return vm_throw(vm, "TypeError", "ffi.call passes int, double, bool, and string arguments");
        }
    }
    kinds[n] = 0;
    uint64_t slots[12] = {0};
    for (int i = 0; i < n; i++) {
        Value v = args[i + 2];
        switch (kinds[i]) {
        case 'd':
        case 'f': {
            if (!IS_INT(v) && !IS_DOUBLE(v))
                return vm_throw(vm, "TypeError", "ffi.call argument %d must be a number", i + 1);
            double d = AS_NUM(v);
            if (kinds[i] == 'f') {
                float x = (float)d;
                uint32_t bits;
                memcpy(&bits, &x, 4);
                slots[i] = bits;
            } else
                memcpy(&slots[i], &d, 8);
            break;
        }
        case 's':
            if (!IS_STRING(v))
                return vm_throw(vm, "TypeError", "ffi.call argument %d must be a string", i + 1);
            slots[i] = (uint64_t)(uintptr_t)AS_CSTR(v);
            break;
        case 'b':
            if (!IS_BOOL(v))
                return vm_throw(vm, "TypeError", "ffi.call argument %d must be a bool", i + 1);
            slots[i] = v.as.b ? 1 : 0;
            break;
        default:
            if (!IS_INT(v))
                return vm_throw(vm, "TypeError", "ffi.call argument %d must be an int", i + 1);
            slots[i] = (uint64_t)v.as.i;
        }
    }
    uint64_t bits = 0;
    if (!ffi_invoke(vm, (void *)(intptr_t)function, result, kinds, slots, &bits))
        return false;
    switch (result) {
    case 'v':
        *out = val_null();
        break;
    case 'd': {
        double d;
        memcpy(&d, &bits, 8);
        *out = val_double(d);
        break;
    }
    case 'f': {
        float x;
        uint32_t low = (uint32_t)bits;
        memcpy(&x, &low, 4);
        *out = val_double((double)x);
        break;
    }
    case 'w':
        *out = val_int((int64_t)(int32_t)(uint32_t)bits);
        break;
    case 'b':
        *out = val_bool((bits & 0xff) != 0);
        break;
    case 's':
        *out = ffi_str(vm, bits ? (const char *)(uintptr_t)bits : "");
        break;
    default:
        *out = val_int((int64_t)bits);
    }
    return true;
}

void lib_ffi_module(VM *vm, ObjModule *m) {
    module_set_native(vm, m, "open", ffi_open, 1, 1);
    module_set_native(vm, m, "symbol", ffi_symbol, 2, 2);
    module_set_native(vm, m, "call", ffi_call, 2, 14);
    module_set_native(vm, m, "string", ffi_string, 1, 1);
    module_set_native(vm, m, "close", ffi_close, 1, 1);
}
