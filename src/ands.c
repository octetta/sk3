#define ANDS_IMPLEMENTATION
#include "ands.h"
#include "skode-dict.h"

static int sk3_ands_builtin_lookup(const char *atom) {
    const skode_word_t *w = skode_dict_find_by_name(skode_dict_global_vocab(), atom);
    return (w && strcmp(w->name, atom) == 0);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
#endif
static void sk3_ands_init_builtins(void) {
    ands_set_builtin_lookup(sk3_ands_builtin_lookup);
}
