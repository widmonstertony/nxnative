#pragma once
#include <stddef.h>
#include <strings.h>
#include "dmsh_chain.h"
// Explicit per-game contract coexistence keeps completed titles on their frozen
// chain. New resources require their own complete stamp and matching framework.
static inline const char *dm_shader_chain_for_game(const char *title) {
#ifndef DM_NVN_MODERN_RENDERER
    if (title && !strcasecmp(title,"0400A3A01EE4C000")) return "a432daafc3d0";
    if (title && !strcasecmp(title,"0400C3F00006E000")) return "b88c9e5f457c";
#endif
    return DMSH_CHAIN;
}

static inline const char *dm_shader_contract_for_game(const char *title) {
#ifndef DM_NVN_MODERN_RENDERER
    if (title && !strcasecmp(title,"0400A3A01EE4C000")) return "40de2f5c046d8bf9e353a844c54ca7cbd9ffb5311250a06edb1957644fb7689c";
    if (title && !strcasecmp(title,"0400C3F00006E000")) return "b88c9e5f457cf0954b7b52ccc4b72b0259da903c8d2cab782b0e5ff99d49d35d";
#endif
    return NULL;
}
