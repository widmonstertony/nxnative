// Symbol lookup over the common module table used by both loaders.

static const Elf64_Sym *module_sym_linear(module_t *m, const char *name) {
    for (unsigned i = 1; i < m->nsym; i++) {
        const Elf64_Sym *s = &m->symtab[i];
        if (s->st_shndx && !strcmp(m->strtab + s->st_name, name)) return s;
    }
    return NULL;
}
// Symbol name hash table: inserted in ascending index order, not overwritten if the same name is already there ⇒ lookup results are identical, entry by entry, to a linear scan (the first defined symbol with that name).
// Of the 91–99 ms of ① host loading, relocation + forced take-over took 77–86 ms, mainly because every by-name relocation scanned the symbol tables of two modules linearly
static uint32_t sym_hash(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return h; }
static void build_symhash(module_t *m) {
    unsigned cap = 16; while (cap < m->nsym * 2) cap <<= 1;
    m->symh = calloc(cap, sizeof *m->symh); m->symh_mask = cap - 1;
    for (unsigned i = 1; i < m->nsym; i++) {
        const Elf64_Sym *s = &m->symtab[i]; if (!s->st_shndx) continue;
        const char *nm = m->strtab + s->st_name;
        for (unsigned j = sym_hash(nm) & m->symh_mask;; j = (j + 1) & m->symh_mask) {
            if (!m->symh[j]) { m->symh[j] = i; break; }
            if (!strcmp(m->strtab + m->symtab[m->symh[j]].st_name, nm)) break;   // The same name already exists with a smaller index: keep that one
        }
    }
}
static unsigned long g_symchk_n, g_symchk_bad;
static const Elf64_Sym *module_find_sym(module_t *m, const char *name) {
    if (!m->symh) return module_sym_linear(m, name);
    const Elf64_Sym *r = NULL;
    for (unsigned j = sym_hash(name) & m->symh_mask; m->symh[j]; j = (j + 1) & m->symh_mask) {
        const Elf64_Sym *s = &m->symtab[m->symh[j]];
        if (!strcmp(m->strtab + s->st_name, name)) { r = s; break; }
    }
    static int chk = -1; if (chk < 0) chk = getenv("DM_SYMCHECK") != NULL;
    if (chk) { const Elf64_Sym *l = module_sym_linear(m, name); g_symchk_n++;
               if (l != r) { g_symchk_bad++; LOG("[RED] DM_SYMCHECK: %s in %s hash %p ≠ linear %p", name, m->name, (const void *)r, (const void *)l); } }
    return r;
}
void *module_sym(module_t *m, const char *name) {
    const Elf64_Sym *s = module_find_sym(m, name);
    return s ? m->base + s->st_value : NULL;
}
static const Elf64_Sym *module_find_export(module_t *m, const char *name) {
    const Elf64_Sym *s = module_find_sym(m, name);
    if (!s || ELF64_ST_BIND(s->st_info) != STB_LOCAL) return s;
    // The general index keeps the first definition. A local definition with the same name cannot hide a later export.
    for (s++; s < m->symtab + m->nsym; s++)
        if (s->st_shndx && ELF64_ST_BIND(s->st_info) != STB_LOCAL && !strcmp(m->strtab + s->st_name, name)) return s;
    return NULL;
}
static void *loaded_sym(const char *name) {   // caller holds g_modules_mu, or is doing startup relocation before guest threads run
    for (int i = 0; i < g_nloaded; i++) { void *p = module_sym(g_loaded[i], name); if (p) return p; }
    return NULL;
}
void *guest_sym(const char *name) {
    pthread_rwlock_rdlock(&g_modules_mu); void *p = loaded_sym(name); pthread_rwlock_unlock(&g_modules_mu);
    return p;
}
void *guest_next_sym(const void *caller, const char *name) {
    void *symbol = NULL;
    pthread_rwlock_rdlock(&g_modules_mu);
    module_t *from = module_of(caller);
    int i = 0;
    while (i < g_nloaded && g_loaded[i] != from) i++;
    // Horizon walks auto-loaded modules followed by manually loaded ones, starting after the caller's module.
    for (int next = i + 1; next < g_nloaded; next++) {
        module_t *m = g_loaded[next];
        const Elf64_Sym *s = module_find_export(m, name);
        if (s) { symbol = m->base + s->st_value; break; }
    }
    pthread_rwlock_unlock(&g_modules_mu);
    return symbol;
}
void *guest_module_sym(uintptr_t base, const char *name) {
    void *symbol = NULL;
    pthread_rwlock_rdlock(&g_modules_mu);
    for (int i = 0; i < g_nloaded; ++i) {
        module_t *m = g_loaded[i];
        if ((uintptr_t)m->base == base) { symbol = module_sym(m, name); break; }
    }
    pthread_rwlock_unlock(&g_modules_mu);
    return symbol;
}

// Modules that may hold Nintendo's SDK: sdk first, then subsdk0, subsdk1, ... in numerical order.
// Most games ship an sdk module; some (such as 30XX) ship only subsdk modules with the SDK in subsdk0.
static int subsdk_index(const char *name) {
    if (strncmp(name, "subsdk", 6) || !name[6]) return -1;
    for (const char *p = name + 6; *p; p++) if (*p < '0' || *p > '9') return -1;
    return atoi(name + 6);
}
int dm_sdk_modules(module_t **out, int max) {
    int n = 0;
    for (int i = 0; i < g_nmod && n < max; i++) if (!strcmp(g_mod[i].name, "sdk")) out[n++] = &g_mod[i];
    int first_sub = n;
    for (int i = 0; i < g_nmod && n < max; i++) {
        int idx = subsdk_index(g_mod[i].name);
        if (idx < 0) continue;
        int pos = n++;
        while (pos > first_sub && subsdk_index(out[pos - 1]->name) > idx) { out[pos] = out[pos - 1]; pos--; }
        out[pos] = &g_mod[i];
    }
    return n;
}

// Decode ShowKeyboardArg.workBuf's byte offset from one of the SDK's initial-text helpers (SetInitialText / SetInitialTextUtf8).
// Both functions write initialStringOffset (+0x3c0) and initialStringLength (+0x3c4) through the same ShowKeyboardArg* register,
// then load workBuf with a 64-bit unsigned-offset LDR from that register at an offset >= 0x3c8 (verified across 162 SDK binaries,
// SDK 1.3.1–22.2.8: +0x3e0 on SDK 1, +0x400 on SDK 3–5, +0x4d0 on SDK 6–16, +0x518 on SDK 18–22). Returns 0 if ambiguous or unrecognized.
static size_t swkbd_fn_workbuf_offset(const module_t *m, const Elf64_Sym *s) {
    if (!s || !s->st_shndx || (s->st_value & 3) || s->st_size < 16 || s->st_size > 0x1000 ||
        s->st_value > m->text_end || s->st_size > m->text_end - s->st_value) return 0;
    size_t n = (size_t)(s->st_size / 4);
    int reg_off = -1, reg_len = -1;
    for (size_t i = 0; i < n; i++) {
        uint32_t w; memcpy(&w, m->base + s->st_value + i * 4, sizeof w);
        if ((w & 0xFFC00000u) != 0xB9000000u) continue;   // str wRt, [xRn, #imm]
        int rn = (int)((w >> 5) & 31u);
        if (rn == 31) continue;
        size_t imm = (size_t)((w >> 10) & 0xFFFu) * 4;
        if (imm == 0x3c0) { if (reg_off >= 0 && reg_off != rn) return 0; reg_off = rn; }
        else if (imm == 0x3c4) { if (reg_len >= 0 && reg_len != rn) return 0; reg_len = rn; }
    }
    if (reg_off < 0 || reg_off != reg_len) return 0;
    size_t work_off = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t w; memcpy(&w, m->base + s->st_value + i * 4, sizeof w);
        if ((w & 0xFFC00000u) != 0xF9400000u) continue;   // ldr xRt, [xRn, #imm]
        if ((int)((w >> 5) & 31u) != reg_off) continue;
        size_t imm = (size_t)((w >> 10) & 0xFFFu) * 8;
        if (imm < 0x3c8 || imm > 0x1000) continue;
        if (work_off && work_off != imm) return 0;
        work_off = imm;
    }
    return work_off;
}

size_t dm_sdk_swkbd_workbuf_offset(void) {
    static const char k_set_u16[] = "_ZN2nn5swkbd14SetInitialTextEPNS0_15ShowKeyboardArgEPKDs";
    static const char k_set_u8[] = "_ZN2nn5swkbd18SetInitialTextUtf8EPNS0_15ShowKeyboardArgEPKc";
    module_t *ms[16]; int nms = dm_sdk_modules(ms, 16);
    for (int i = 0; i < nms; i++) {
        module_t *m = ms[i];
        if (!m->base || !m->symtab || !m->strtab || m->nsym < 2 || !m->text_end) continue;
        const Elf64_Sym *s16 = module_find_export(m, k_set_u16);
        const Elf64_Sym *s8 = module_find_export(m, k_set_u8);
        if (!s16 && !s8) continue;
        size_t o16 = s16 ? swkbd_fn_workbuf_offset(m, s16) : 0;
        size_t o8 = s8 ? swkbd_fn_workbuf_offset(m, s8) : 0;
        if (s16 && s8) return o16 && o16 == o8 ? o16 : 0;
        return o16 ? o16 : o8;
    }
    return 0;
}
