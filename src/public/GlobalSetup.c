#include "pocketpy/objects/base.h"
#include "pocketpy/objects/codeobject.h"
#include "pocketpy/pocketpy.h"

#include "pocketpy/common/utils.h"
#include "pocketpy/common/name.h"
#include "pocketpy/debugger/dap.h"
#include "pocketpy/interpreter/vm.h"
#include <stdlib.h>

#include <emscripten/emscripten.h>

VM* maybe_pk_current_vm;

static bool pk_initialized;
static bool pk_finalized;

static py_TValue _True, _False, _None, _NIL;
static py_AppCallbacks pk_app_callbacks = {
    .malloc = malloc,
    .realloc = realloc,
    .free = free,
};

void py_initialize() {
    c11__rtassert(!pk_finalized);

    if(pk_initialized) {
        // c11__abort("py_initialize() can only be called once!");
        return;
    }

#if PK_ENABLE_OS
    py_AppCallbacks* callbacks = py_appcallbacks();
    callbacks->debugger_waitforattach = dap_waitforattach;
    callbacks->debugger_status = dap_status;
    callbacks->debugger_exceptionbreakpoint = dap_exceptionbreakpoint;
    callbacks->debugger_exit = dap_exit;
#endif

    pk_names_initialize();

    // check endianness
    int x = 1;
    bool is_little_endian = *(char*)&x == 1;
    if(!is_little_endian) c11__abort("is_little_endian != true");

    _Static_assert(sizeof(py_TValue) == 24, "sizeof(py_TValue) != 24");
    _Static_assert(offsetof(py_TValue, extra) == 4, "offsetof(py_TValue, extra) != 4");

    // check sizes
    _Static_assert(sizeof(float) == 4, "");
    _Static_assert(sizeof(double) == 8, "");

    // initialize some convenient references
    py_newbool(&_True, true);
    py_newbool(&_False, false);
    py_newnone(&_None);
    py_newnil(&_NIL);

    pk_initialized = true;
}

void* py_createvm() {
    VM* vm = py_malloc(sizeof(VM));
    memset(vm, 0, sizeof(VM));
    py_switchvm(vm);
    VM__ctor(vm);
    return vm;
}

void PK_API py_switchvm(void* vm) {
    if(!vm) c11__abort("cannot switch to NULL vm!");
    maybe_pk_current_vm = vm;
}

void PK_API freevm() {
    VM__dtor(pk_current_vm);
    py_free(pk_current_vm);
    maybe_pk_current_vm = NULL;
}

void py_finalize() {
    if(pk_finalized) c11__abort("py_finalize() can only be called once!");
    pk_finalized = true;
    pk_names_finalize();
}

py_Callbacks* py_callbacks() { return &pk_current_vm->callbacks; }

py_AppCallbacks* py_appcallbacks() { return &pk_app_callbacks; }

/////////////////////////////

void py_sys_setargv(int argc, char** argv) {
    py_GlobalRef sys = py_getmodule("sys");
    py_Ref argv_list = py_getdict(sys, py_name("argv"));
    py_list_clear(argv_list);
    for(int i = 1; i < argc; i++) {
        py_newstr(py_list_emplace(argv_list), argv[i]);
    }
}

void py_sys_settrace(py_TraceFunc func, bool reset) {
    TraceInfo* info = &pk_current_vm->trace_info;
    info->func = func;
    if(!reset) return;
    if(info->prev_loc.src) {
        PK_DECREF(info->prev_loc.src);
        info->prev_loc.src = NULL;
    }
    info->prev_loc.lineno = -1;
}

static void _js_tracefunc(py_Frame* frame, enum py_TraceEvent event) {
    const char* const event_name = event == TRACE_EVENT_LINE    ? "line"
                                   : event == TRACE_EVENT_POP   ? "pop"
                                   : event == TRACE_EVENT_ERROR ? "error"
                                                                : "push";
    // clang-format off
    EM_ASM(({
        self.value = { type: UTF8ToString($0), frame: $1 };
    }), event_name, frame);
    // clang-format on
    void (*f)() = get_pk_current_vm()->ctx;
    f();
}

void py_sys_settrace_js(void (*f)()) {
    get_pk_current_vm()->ctx = f;
    py_sys_settrace(&_js_tracefunc, true);
}

void py_gc_maybe_collect() {
    if(pk_current_vm->heap.gc_enabled) ManagedHeap__collect_hint(&pk_current_vm->heap);
}

int py_gc_collect() {
    ManagedHeap* heap = &pk_current_vm->heap;
    return ManagedHeap__collect(heap);
}

/////////////////////////////

void* py_malloc(size_t size) { return pk_app_callbacks.malloc(size); }

void* py_realloc(void* ptr, size_t size) { return pk_app_callbacks.realloc(ptr, size); }

void py_free(void* ptr) { pk_app_callbacks.free(ptr); }

/////////////////////////////

py_GlobalRef py_True() { return &_True; }

py_GlobalRef py_False() { return &_False; }

py_GlobalRef py_None() { return &_None; }

py_GlobalRef py_NIL() { return &_NIL; }

/////////////////////////////

const char* pk_opname(Opcode op) {
    const static char* OP_NAMES[] = {
#define OPCODE(name) #name,
#include "pocketpy/xmacros/opcodes.h"
#undef OPCODE
    };
    return OP_NAMES[op];
}
