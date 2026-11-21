#include "pocketpy/common/sstream.h"
#include "pocketpy/export.h"
#include "pocketpy/objects/base.h"
#include "pocketpy/objects/exception.h"
#include "pocketpy/pocketpy.h"
#include "pocketpy/common/name.h"
#include "pocketpy/interpreter/vm.h"

#include <emscripten/emscripten.h>

py_Frame* PK_API js_frame_get_back(py_Frame* frame) { return frame->f_back; }

// Frame pointers and borrowed results are only valid while the frame is alive.
const char* PK_API js_frame_get_name(py_Frame* frame) { return frame->co->name->data; }

int PK_API js_frame_get_line(py_Frame* frame) { return Frame__lineno(frame); }

py_Ref PK_API js_frame_get_locations(py_Frame* frame) { return frame->p0 + frame->location_offset; }

const char* PK_API js_frame_get_filename(py_Frame* frame) { return frame->co->src->filename->data; }

py_StackRef PK_API js_frame_push_locals(py_Frame* frame) {
    py_StackRef out = py_pushtmp();
    py_Frame_newlocals(frame, out);
    return out;
}

py_StackRef PK_API js_frame_push_globals(py_Frame* frame) {
    py_StackRef out = py_pushtmp();
    py_Frame_newglobals(frame, out);
    return out;
}

int PK_API js_frame_get_exception_count(py_Frame* frame) { return frame->exc_stack.length; }

// Return a borrowed reference, ordered from the innermost handler outward.
// Nil entries and indices outside the exception stack return NULL.
py_Ref PK_API js_frame_get_exception(py_Frame* frame, int index) {
    if(index < 0 || index >= frame->exc_stack.length) return NULL;
    FrameExcInfo* info =
        c11__at(FrameExcInfo, &frame->exc_stack, frame->exc_stack.length - 1 - index);
    return py_isnil(&info->exc) ? NULL : &info->exc;
}

static void js_convert_py_ref(py_Ref ref, bool allow_module);

static bool js_convert_dict_item(py_Ref key, py_Ref value, void* ctx) {
    py_Ref dict = ctx;
    js_convert_py_ref(key, false);
    // Each dictionary holds its own pending key while nested values convert.
    // clang-format off
    EM_ASM({ self.seen.get($0).pendingKey = self.value; }, dict->_obj);
    // clang-format on
    js_convert_py_ref(value, false);
    // clang-format off
    EM_ASM({
        const dict = self.seen.get($0);
        dict.set(dict.pendingKey, self.value);
        delete dict.pendingKey;
    }, dict->_obj);
    // clang-format on
    return true;
}

static bool js_convert_namedict_item(py_Name name, py_Ref value, void* ctx) {
    py_Ref dict = ctx;
    js_convert_py_ref(value, false);
    // clang-format off
    EM_ASM({
        self.seen.get($0).set(UTF8ToString($1), self.value);
    }, dict->_obj, py_name2str(name));
    // clang-format on
    return true;
}

static void js_convert_py_object(py_Ref ref) {
    // clang-format off
    bool seen = EM_ASM_INT({
        if(!self.seen.has($0)) return 0;
        self.value = self.seen.get($0);
        return 1;
    }, ref->_obj);
    // clang-format on

    if(seen) return;

    assert(ref->_obj != NULL);

    const bool is_array = ref->type == tp_list || ref->type == tp_tuple;
    // Register containers before visiting their contents to stop cycles.
    // clang-format off
    EM_ASM({ self.seen.set($0, $1 ? [] : new Map()); }, ref->_obj, (int)is_array);
    // clang-format on

    if(is_array) {
        int length = ref->type == tp_list ? py_list_len(ref) : py_tuple_len(ref);
        for(int i = 0; i < length; i++) {
            py_Ref item = ref->type == tp_list ? py_list_getitem(ref, i) : py_tuple_getitem(ref, i);
            js_convert_py_ref(item, false);
            // clang-format off
            EM_ASM({ self.seen.get($0).push(self.value); }, ref->_obj);
            // clang-format on
        }
    } else if(ref->type == tp_dict) {
        py_dict_apply(ref, js_convert_dict_item, ref);
    } else {
        py_applydict(ref->type == tp_module ? ref : py_getslot(ref, 0),
                     js_convert_namedict_item,
                     ref);
    }
    // clang-format off
    EM_ASM({ self.value = self.seen.get($0); }, ref->_obj);
    // clang-format on
}

static void js_convert_py_ref(py_Ref ref, bool allow_module) {
    // clang-format off
    switch(ref->type) {
        case tp_nil:
        case tp_NoneType:
            EM_ASM({ self.value = null; });
            break;
        case tp_int:
            EM_ASM({ self.value = $0; }, (int)py_toint(ref));
            break;
        case tp_float:
            EM_ASM({ self.value = $0; }, py_tofloat(ref));
            break;
        case tp_bool:
            EM_ASM({ self.value = !!$0; }, (int)py_tobool(ref));
            break;
        case tp_str: {
            c11_sv value = py_tosv(ref);
            EM_ASM({
                const start = Number($0);
                self.value = new TextDecoder().decode(HEAPU8.subarray(start, start + $1));
            }, value.data, value.size);
            break;
        }
        case tp_function: {
            Function* function = py_touserdata(ref);
            EM_ASM({
                self.value = ({type: "function", name: UTF8ToString($0), line: $1});
            }, function->decl->code.name->data, function->decl->code.start_line);
            break;
        }
        case tp_type:
            EM_ASM({
                self.value = "<class '" + UTF8ToString($0) + "'>";
            }, py_tpname(py_totype(ref)));
            break;
        case tp_list:
        case tp_tuple:
        case tp_dict:
        case tp_namedict:
            return js_convert_py_object(ref);
        case tp_module: {
            if (allow_module) {
                py_ModuleInfo* module = py_touserdata(ref);
                js_convert_py_object(ref);
                EM_ASM({
                    self.value = ({
                        type: "module",
                        name: UTF8ToString($0),
                        globals: self.value
                    });
                }, module->path->data);
                break;
            } else {
                /*fallthrough*/
            }
        }
        default: {
            if (py_isinstance(ref, tp_BaseException)) {
                const char* name = py_tpname(ref->type);
                char* msg = safe_stringify_exception(ref);

                c11_sbuf ss;
                c11_sbuf__ctor(&ss);
                c11_sbuf__write_traceback(&ss, ref);
                c11_string* res = c11_sbuf__submit(&ss);

                EM_ASM(({
                    self.value = {
                        type: "error",
                        name: UTF8ToString($0),
                        message: UTF8ToString($1),
                        traceback: UTF8ToString($2)
                    };
                }), name, msg, res->data);
                py_free(msg);
                c11_string__delete(res);
            } else {
                EM_ASM({
                    self.value = ({
                        type: "object",
                        class: UTF8ToString($0),
                        ptr: $1
                    });
                }, py_tpname(ref->type), ref->_obj);
            }
            break;
        }
    }
    // clang-format on
}

void PK_API js_from_py_ref(py_Ref ref) {
    // clang-format off
    EM_ASM({ self.seen = new Map(); });
    // clang-format on
    js_convert_py_ref(ref, true);
    // clang-format off
    EM_ASM({ delete self.seen; });
    // clang-format on
}

void PK_API js_from_exc() { js_from_py_ref(&get_pk_current_vm()->unhandled_exc); }

void PK_API js_set_printer(void (*f)(const char*)) { py_callbacks()->print = f; }

bool PK_API js_any_frame_has_exception_handlers(py_Frame* frame) {
    while(frame) {
        if(frame->exc_stack.length > 0) return true;
        frame = frame->f_back;
    }
    return false;
}

py_Type PK_API js_runtime_error_type() PY_RAISE { return tp_RuntimeError; }

bool PK_API js_make_exception(py_Type type, const char* message) PY_RAISE {
    return py_exception(type, message);
}

void PK_API js_copy_py_value(py_Ref dest, py_Ref src) { *dest = *src; }

py_Ref PK_API js_py_arg(py_Ref arr, size_t idx) { return &arr[idx]; }