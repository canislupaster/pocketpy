#pragma once

#include "pocketpy/common/utils.h"
#include "pocketpy/pocketpy.h"

typedef struct PyObject PyObject;
typedef struct VM VM;

[[maybe_unused]] static VM* get_pk_current_vm() {
    extern PK_THREAD_LOCAL VM* maybe_pk_current_vm;
    if(!maybe_pk_current_vm) c11__abort("no VM initialized");
    return maybe_pk_current_vm;
}

#define pk_current_vm get_pk_current_vm()

typedef struct py_TValue {
    py_Type type;
    bool is_ptr;
    int extra;

    union {
        int64_t _i64;
        double _f64;
        bool _bool;
        py_CFunction _cfunc;
        PyObject* _obj;
        c11_vec2 _vec2;
        c11_vec2i _vec2i;
        c11_vec3 _vec3;
        c11_vec3i _vec3i;
        c11_vec4i _vec4i;
        c11_color32 _color32;
        void* _ptr;
        char _chars[16];
    };
} py_TValue;
