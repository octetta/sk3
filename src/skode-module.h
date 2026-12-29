#ifndef SKODE_MODULE_CONTRACT_H
#define SKODE_MODULE_CONTRACT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Layer 3 Contract: Skode VM & Pluggable Domain Word Modules
 *
 * Separates the inner Skode VM & Runtime Executor from optional domain
 * wordsets (core, dsp, seq, auto, data, system, host).
 */

typedef struct skode_vm skode_vm_t;

typedef struct skode_module_desc {
    const char *name;
    uint32_t abi_version;
    int (*register_words)(skode_vm_t *vm, void *ctx);
    void *ctx;
} skode_module_desc_t;

#define SKODE_MODULE_ABI_VERSION 1U

int skode_register_module(skode_vm_t *vm, const skode_module_desc_t *module);
int skode_module_count(void);
const skode_module_desc_t *skode_module_get(int index);
const skode_module_desc_t *skode_module_find(const char *name);

const skode_module_desc_t *skode_module_dsp(void);
const skode_module_desc_t *skode_module_seq(void);
const skode_module_desc_t *skode_module_data(void);
const skode_module_desc_t *skode_module_system(void);

#ifdef __cplusplus
}
#endif

#endif /* SKODE_MODULE_CONTRACT_H */
