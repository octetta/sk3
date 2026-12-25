#include "skode_module.h"

#include <string.h>

#define SKODE_MODULE_MAX 32

typedef struct {
    const skode_module_desc_t *desc;
} skode_module_slot_t;

static skode_module_slot_t s_modules[SKODE_MODULE_MAX];
static int s_module_count = 0;

int skode_register_module(skode_vm_t *vm, const skode_module_desc_t *module) {
    if (!module || !module->name || module->abi_version != SKODE_MODULE_ABI_VERSION) {
        return -1;
    }
    for (int i = 0; i < s_module_count; i++) {
        if (s_modules[i].desc && strcmp(s_modules[i].desc->name, module->name) == 0) {
            if (module->register_words) {
                return module->register_words(vm, module->ctx);
            }
            return 0;
        }
    }
    if (s_module_count >= SKODE_MODULE_MAX) {
        return -1;
    }
    s_modules[s_module_count++].desc = module;
    if (module->register_words) {
        return module->register_words(vm, module->ctx);
    }
    return 0;
}

int skode_module_count(void) {
    return s_module_count;
}

const skode_module_desc_t *skode_module_get(int index) {
    if (index < 0 || index >= s_module_count) return NULL;
    return s_modules[index].desc;
}

const skode_module_desc_t *skode_module_find(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < s_module_count; i++) {
        if (s_modules[i].desc && strcmp(s_modules[i].desc->name, name) == 0) {
            return s_modules[i].desc;
        }
    }
    return NULL;
}
