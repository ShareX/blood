// FORK PATCH: #12. The face for a character that neither the run's face nor the fixed fallback
// (DejaVu Sans or Noto Sans) has. text_linux.c (drawing) and wgpu_linux.c (measuring) both include
// this, so the two always pick the same face and carets and selections stay on their glyphs.
//
// Fontconfig sorts its faces for "sans-serif" once, at the first such character, in the order the
// user's locale prefers; the answer for a character is the first of them whose FC_CHARSET has it.
// It depends on the character alone, never on what was looked up before.
#ifndef BLOOD_UI_TEXT_FALLBACK_LINUX_H
#define BLOOD_UI_TEXT_FALLBACK_LINUX_H
#include <stdbool.h>
#include <stdint.h>
#include <fontconfig/fontconfig.h>

// Recent answers, "no face has it" included; a character with no answer here is looked up again.
#define UI_FALLBACK_MEMO 256u
// Answers are indices into the sorted list, and go into glyph cache keys.
#define UI_FALLBACK_MAX_FACES 4096

typedef struct {
    FcFontSet *set;
    bool       listed;
    struct { uint32_t cp; int32_t face; } memo[UI_FALLBACK_MEMO];
} UiFallback;

// The file of face 'face', as ui_fallback_find answered it. Faces FreeType cannot draw here at any
// size (bitmap and colour faces) answer false.
static inline bool ui_fallback_file(const UiFallback *f, int face, const char **path, int *index) {
    if (!f->set || face < 0 || face >= f->set->nfont) return false;
    FcPattern *p = f->set->fonts[face];
    FcChar8 *file = NULL;
    FcBool scalable = FcFalse, colour = FcFalse;
    if (FcPatternGetBool(p, FC_SCALABLE, 0, &scalable) != FcResultMatch || !scalable) return false;
    if (FcPatternGetBool(p, FC_COLOR, 0, &colour) == FcResultMatch && colour) return false;
    if (FcPatternGetString(p, FC_FILE, 0, &file) != FcResultMatch || !file) return false;
    if (FcPatternGetInteger(p, FC_INDEX, 0, index) != FcResultMatch) *index = 0;
    *path = (const char *)file;
    return true;
}

// The face that covers 'cp', or -1 when none does.
static inline int ui_fallback_find(UiFallback *f, uint32_t cp) {
    // Controls have no glyph anywhere.
    if (cp < 0x20u || (cp >= 0x7Fu && cp < 0xA0u)) return -1;
    uint32_t slot = (cp ^ (cp >> 8)) % UI_FALLBACK_MEMO;
    if (f->memo[slot].cp == cp) return f->memo[slot].face;
    if (!f->listed) {
        f->listed = true;
        FcPattern *pat = FcPatternCreate();
        if (pat) {
            FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)"sans-serif");
            FcPatternAddInteger(pat, FC_WEIGHT, FC_WEIGHT_REGULAR);
            FcConfigSubstitute(NULL, pat, FcMatchPattern);
            FcDefaultSubstitute(pat);
            FcResult res = FcResultNoMatch;
            // Trimmed: a face that adds no character to the ones before it is left out.
            f->set = FcFontSort(NULL, pat, FcTrue, NULL, &res);
            FcPatternDestroy(pat);
        }
    }
    int found = -1;
    int n = f->set ? (f->set->nfont < UI_FALLBACK_MAX_FACES ? f->set->nfont : UI_FALLBACK_MAX_FACES) : 0;
    for (int i = 0; i < n && found < 0; i++) {
        FcCharSet *cs = NULL;
        const char *path = NULL;
        int index = 0;
        if (FcPatternGetCharSet(f->set->fonts[i], FC_CHARSET, 0, &cs) == FcResultMatch && cs &&
            FcCharSetHasChar(cs, cp) && ui_fallback_file(f, i, &path, &index)) {
            found = i;
        }
    }
    f->memo[slot].cp = cp;
    f->memo[slot].face = found;
    return found;
}

static inline void ui_fallback_free(UiFallback *f) {
    if (f->set) FcFontSetDestroy(f->set);
    *f = (UiFallback){ 0 };
}

#endif
