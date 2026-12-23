/* Native stand-in for Undertale's text writer, obj_base_writer's Draw (see
 * of_native.c). Included by game_undertale.c only.
 *
 * Starting point: Cinnamon's gml_object_obj_base_writer_draw_0 (WAD 16 path),
 * https://github.com/Project-Sunshine-Native/cinnamon-runner at 36d0a8f,
 * AGPL-3.0. Rewritten here against this game's own bytecode (BS_DISASM), which
 * is the reference: every value keeps the type the bytecode leaves, the same
 * built-in functions are called in the same order with the same arguments
 * (random() included, so the random sequence is unchanged), and the two
 * callees it inlines, scr_setfont and SCR_NEWLINE, are fingerprinted first.
 *
 * Every frame a dialogue box is open the event walks the text from its first
 * character to the one being typed and draws each letter on its own: 5000 to
 * 8000 interpreted operations a frame in Flowey's talk. Handled here: English,
 * horizontal text, shake up to 38, letters, "&" line breaks, "^n" pauses, the
 * colour commands, \E and \F with a digit, \S, and the "/" and "%" endings.
 * Anything else (icons, choices, \T, \z, \M, \C, vertical or Japanese text,
 * the special shakes, letters outside ASCII) is found by a dry walk over the
 * same characters before anything changes, and left to the bytecode. */

enum {
    UW_VTEXT, UW_WRITINGX, UW_WRITINGY, UW_WRITINGXEND, UW_VSPACING, UW_MYX, UW_MYY, UW_STRINGPOS,
    UW_ORIGINAL, UW_MYCOLOR, UW_MYFONT, UW_SHAKE, UW_SPACING, UW_HSCALE, UW_VSCALE, UW_HALT,
    UW_STRINGNO, UW_MYSTRING, UW_TEXTSPEED,
    UW_LANGUAGE, UW_TYPER, UW_FACEEMOTION, UW_FACECHOICE, UW_FACECHANGE, UW_VAR_COUNT
};
#define UW_FIRST_GLOBAL UW_LANGUAGE
enum {
    UW_FN_SET_FONT, UW_FN_SET_COLOR, UW_FN_RANDOM, UW_FN_SURFACE_WIDTH, UW_FN_ROUND, UW_FN_TEXT_TRANSFORMED,
    UW_FN_REAL, UW_FN_DESTROY, UW_FN_COUNT
};
static int32_t uwVars[UW_VAR_COUNT];
static BuiltinFunc uwFn[UW_FN_COUNT];
static int32_t uwReplaceButtons; /* code index of scr_replace_buttons_pc */

static bool uwResolve(VMContext *ctx) {
    if (writerVarsResolved != 0) return writerVarsResolved > 0;
    writerVarsResolved = -1;
    /* Inlined: scr_setfont (draw_set_font of its argument, in English) and SCR_NEWLINE,
     * which script_execute(153) runs. */
    static const char *const callees[] = { "gml_Script_scr_setfont", "gml_Script_SCR_NEWLINE" };
    static const uint32_t lengths[] = { 156, 108 };
    static const uint64_t hashes[] = { 0x194dc81ab7dbe923ull, 0x620eb40739895eb8ull };
    for (int i = 0; i < 2; i++) {
        uint32_t length = 0;
        if (VM_codeHash(ctx, callees[i], &length) != hashes[i] || length != lengths[i]) return false;
    }
    const Scpt *scripts = &ctx->dataWin->scpt;
    if (scripts->count <= 153 || scripts->scripts[153].name == NULL || strcmp(scripts->scripts[153].name, "SCR_NEWLINE") != 0) return false;
    ptrdiff_t slot = shgeti(ctx->codeIndexByName, "gml_Script_scr_replace_buttons_pc");
    if (slot < 0) return false;
    uwReplaceButtons = ctx->codeIndexByName[slot].value;
    static const char *const names[UW_VAR_COUNT] = {
        "vtext", "writingx", "writingy", "writingxend", "vspacing", "myx", "myy", "stringpos",
        "originalstring", "mycolor", "myfont", "shake", "spacing", "htextscale", "vtextscale", "halt",
        "stringno", "mystring", "textspeed",
        "language", "typer", "faceemotion", "facechoice", "facechange"
    };
    static const char *const functions[UW_FN_COUNT] = {
        "draw_set_font", "draw_set_color", "random", "surface_get_width", "round", "draw_text_transformed",
        "real", "instance_destroy"
    };
    for (int i = 0; i < UW_VAR_COUNT; i++) uwVars[i] = VM_getOrAllocateVarID(ctx, names[i]);
    for (int i = 0; i < UW_FN_COUNT; i++) {
        uwFn[i] = VM_findBuiltin(ctx, functions[i]);
        if (uwFn[i] == NULL) return false;
    }
    writerVarsResolved = 1;
    return true;
}

static RValue uwGet(VMContext *ctx, int field) {
    return Instance_getSelfVar(field >= UW_FIRST_GLOBAL ? ctx->globalScopeInstance : ctx->currentCallFrame->self, uwVars[field]);
}
static void uwSet(VMContext *ctx, int field, RValue value) {
    value.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(field >= UW_FIRST_GLOBAL ? ctx->globalScopeInstance : ctx->currentCallFrame->self, uwVars[field], value);
}
static bool uwNumber(RValue value) {
    return (value.type == RVALUE_INT32 || value.type == RVALUE_REAL) && isfinite(RValue_toReal(value));
}
/* Add, Sub and Mul of two numbers: an integer only when both are (wrapping as the VM's int32 does). */
static RValue uwAdd(RValue a, RValue b) {
    if (a.type == RVALUE_INT32 && b.type == RVALUE_INT32) return RValue_makeInt32((int32_t) ((uint32_t) a.int32 + (uint32_t) b.int32));
    return RValue_makeReal(RValue_toReal(a) + RValue_toReal(b));
}
static RValue uwSub(RValue a, RValue b) {
    if (a.type == RVALUE_INT32 && b.type == RVALUE_INT32) return RValue_makeInt32((int32_t) ((uint32_t) a.int32 - (uint32_t) b.int32));
    return RValue_makeReal(RValue_toReal(a) - RValue_toReal(b));
}
static RValue uwMul(RValue a, RValue b) {
    if (a.type == RVALUE_INT32 && b.type == RVALUE_INT32) return RValue_makeInt32((int32_t) ((uint32_t) a.int32 * (uint32_t) b.int32));
    return RValue_makeReal(RValue_toReal(a) * RValue_toReal(b));
}
static RValue uwDiv(RValue a, RValue b) {
    return RValue_makeReal(RValue_toReal(a) / RValue_toReal(b));
}
/* Cmp of two numbers, within the runner's epsilon: -1, 0 or 1. */
static int uwCompare(VMContext *ctx, RValue a, RValue b) {
    GMLReal diff = RValue_toReal(a) - RValue_toReal(b);
    return GMLReal_fabs(diff) <= ctx->runner->mathEpsilon ? 0 : (diff < 0 ? -1 : 1);
}
static RValue uwPushed(RValue value) {
    value.gmlStackType = GML_TYPE_VARIABLE;
    return value;
}
static void uwDiscard(VMContext *ctx, int fn, RValue *args, int32_t count) {
    RValue result = uwFn[fn](ctx, args, count);
    RValue_free(&result);
}
/* string_char_at on a string already checked to be ASCII: the character at n (1-based), or "". */
static char uwCharAt(const char *text, int32_t length, int32_t n) {
    if (n < 1) n = 1;
    return n <= length ? text[n - 1] : '\0';
}
static bool uwColor(char command, int32_t *color) {
    switch (command) {
        case 'R': *color = 255; return true;
        case 'G': *color = 65280; return true;
        case 'W': *color = 16777215; return true;
        case 'Y': *color = 65535; return true;
        case 'X': *color = 0; return true;
        case 'B': *color = 16711680; return true;
        case 'O': *color = 4235519; return true;
        case 'L': *color = 16629774; return true;
        case 'P': *color = 16711935; return true;
        case 'p': *color = 13941759; return true;
        default: return false;
    }
}

/* SCR_NEWLINE for horizontal text: myx = writingx; myy += vspacing. */
static void uwNewline(VMContext *ctx) {
    uwSet(ctx, UW_MYX, uwGet(ctx, UW_WRITINGX));
    uwSet(ctx, UW_MYY, uwAdd(uwGet(ctx, UW_MYY), uwGet(ctx, UW_VSPACING)));
}

/* The extra pixels the bytecode adds to letterx for one letter, before (typer 18)
 * or after (fonts 8 and 9) drawing it. */
static int32_t uwTyper18Shift(char c) {
    switch (c) {
        case 'l': case 'i': case 'I': case '!': case '.': case '?': return 2;
        case 'S': case 'D': case 'A': case '\'': return 1;
        default: return 0;
    }
}
static int32_t uwFontShift(int font, char c) {
    if (font == 8) {
        switch (c) {
            case 'w': case 'm': return 2;
            case 'i': case 'l': return -2;
            case 's': case 'j': return -1;
            default: return 0;
        }
    }
    if (font == 9) {
        switch (c) {
            case 'D': case 'M': case 'C': case 'A': case 'H': case 'B': case 'G': return 1;
            case 'Q': return 3;
            case 'L': case 'K': case 'T': case 'F': case 'J': return -1;
            case '.': case '!': case '?': return -3;
            case 'O': case 'W': return 2;
            case 'I': case '\'': return -6;
            case 'P': case 'R': return -2;
            default: return 0;
        }
    }
    return 0;
}

/* One letter: L_1274 to the end of the loop body (with halfsize 0, vtext 0, English). */
static void uwLetter(VMContext *ctx, Instance *self, char letter) {
    /* An owned copy, as string_char_at gives the bytecode. */
    char *text = safeMalloc(2);
    text[0] = letter; text[1] = '\0';
    RValue myletter = RValue_makeOwnedString(text);
    /* !vtext && myx > writingxend: script_execute(153) */
    if (uwCompare(ctx, uwGet(ctx, UW_MYX), uwGet(ctx, UW_WRITINGXEND)) > 0) uwNewline(ctx);
    RValue letterx = uwGet(ctx, UW_MYX);
    RValue offsetx = RValue_makeReal(0), offsety = RValue_makeReal(0), halfscale = RValue_makeReal(1); /* pushi then pop.v.i: stored as reals */
    /* global.typer == 18: the letter-by-letter nudges, each an Add.i.v of the literal */
    if (uwCompare(ctx, uwGet(ctx, UW_TYPER), RValue_makeInt32(18)) == 0) {
        int32_t shift = uwTyper18Shift(letter);
        if (shift != 0) letterx = uwAdd(letterx, RValue_makeInt32(shift));
    }
    /* scr_setfont(myfont) in English is draw_set_font(argument0) */
    RValue argument = uwPushed(uwGet(ctx, UW_MYFONT));
    uwDiscard(ctx, UW_FN_SET_FONT, &argument, 1);
    argument = uwPushed(uwGet(ctx, UW_MYCOLOR));
    uwDiscard(ctx, UW_FN_SET_COLOR, &argument, 1);
    RValue angle = RValue_makeReal(0);
    /* shake <= 38: offset += random(shake) - shake / 2, x first */
    RValue shake = uwPushed(uwGet(ctx, UW_SHAKE));
    RValue half = uwDiv(shake, RValue_makeReal((GMLReal) 2));
    RValue r = uwFn[UW_FN_RANDOM](ctx, &shake, 1);
    offsetx = uwAdd(offsetx, uwSub(r, half));
    RValue_free(&r);
    r = uwFn[UW_FN_RANDOM](ctx, &shake, 1);
    offsety = uwAdd(offsety, uwSub(r, half));
    RValue_free(&r);
    /* display_scale = surface_get_width(application_surface) / view_wview[view_current] */
    RValue surface = uwPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_APPLICATION_SURFACE, "application_surface", -1));
    RValue width = uwFn[UW_FN_SURFACE_WIDTH](ctx, &surface, 1);
    RValue_free(&surface);
    RValue view = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_VIEW_CURRENT, "view_current", -1);
    RValue viewWidth = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_VIEW_WVIEW, "view_wview", RValue_toInt32(view));
    RValue displayScale = uwDiv(width, viewWidth);
    RValue_free(&width);
    RValue_free(&view);
    RValue_free(&viewWidth);
    /* finalx = round((letterx + offsetx) * display_scale) / display_scale, then y from myy */
    RValue scaled = uwPushed(uwMul(uwAdd(letterx, offsetx), displayScale));
    RValue rounded = uwFn[UW_FN_ROUND](ctx, &scaled, 1);
    RValue finalx = uwDiv(rounded, displayScale);
    RValue_free(&rounded);
    scaled = uwPushed(uwMul(uwAdd(uwGet(ctx, UW_MYY), offsety), displayScale));
    rounded = uwFn[UW_FN_ROUND](ctx, &scaled, 1);
    RValue finaly = uwDiv(rounded, displayScale);
    RValue_free(&rounded);
    RValue draw[6] = {
        uwPushed(finalx), uwPushed(finaly), uwPushed(myletter),
        uwPushed(uwMul(uwGet(ctx, UW_HSCALE), halfscale)), uwPushed(uwMul(uwGet(ctx, UW_VSCALE), halfscale)), uwPushed(angle),
    };
    uwDiscard(ctx, UW_FN_TEXT_TRANSFORMED, draw, 6);
    letterx = uwAdd(letterx, uwGet(ctx, UW_SPACING));
    /* myfont == 8 or 9: the spacing nudges after the letter */
    RValue font = uwGet(ctx, UW_MYFONT);
    int fontNumber = uwCompare(ctx, font, RValue_makeInt32(8)) == 0 ? 8 : uwCompare(ctx, font, RValue_makeInt32(9)) == 0 ? 9 : 0;
    int32_t shift = uwFontShift(fontNumber, letter);
    if (shift > 0) letterx = uwAdd(letterx, RValue_makeInt32(shift));
    else if (shift < 0) letterx = uwSub(letterx, RValue_makeInt32(-shift));
    uwSet(ctx, UW_MYX, letterx);
    RValue_free(&myletter);
}

/* Walks the characters the bytecode's loop visits. With run false it only checks
 * that each is one handled here and changes nothing; with run true it does what
 * the bytecode does. */
static bool uwWalk(VMContext *ctx, Instance *self, const char *text, int32_t length, RValue stringpos, bool run) {
    int32_t n = 1;
    while (uwCompare(ctx, RValue_makeInt32(n), stringpos) <= 0) {
        char ch = uwCharAt(text, length, n);
        if (ch == '^' && uwCharAt(text, length, n + 1) != '0') {
            n = n + 1;
        } else if (ch == '\\') {
            n = n + 1;
            char command = uwCharAt(text, length, n);
            int32_t color;
            if (uwColor(command, &color)) {
                if (run) uwSet(ctx, UW_MYCOLOR, RValue_makeReal((GMLReal) color));
            } else if (command == 'E' || command == 'F') {
                n = n + 1;
                char digit = uwCharAt(text, length, n);
                if (digit < '0' || digit > '9') return false;
                if (run) {
                    char digitText[2] = { digit, '\0' };
                    RValue argument = uwPushed(RValue_makeString(digitText));
                    RValue number = uwFn[UW_FN_REAL](ctx, &argument, 1);
                    uwSet(ctx, command == 'E' ? UW_FACEEMOTION : UW_FACECHOICE, number);
                    RValue_free(&number);
                    RValue_free(&argument);
                    if (command == 'F') uwSet(ctx, UW_FACECHANGE, RValue_makeReal(1));
                }
            } else if (command == 'S') {
                n = n + 1;
            } else {
                return false;
            }
        } else if (ch == '&') {
            if (run) uwNewline(ctx);
        } else if (ch == '/') {
            if (run) {
                int32_t halt = 1;
                char next = uwCharAt(text, length, n + 1);
                if (next == '%') halt = 2;
                else if (next == '^' && uwCharAt(text, length, n + 2) != '0') halt = 4;
                else if (next == '*') halt = 6;
                uwSet(ctx, UW_HALT, RValue_makeReal((GMLReal) halt));
            }
            return true;
        } else if (ch == '%') {
            if (uwCharAt(text, length, n + 1) == '%') {
                if (run) uwDiscard(ctx, UW_FN_DESTROY, NULL, 0);
                return true;
            }
            /* stringno += 1; originalstring = scr_replace_buttons_pc(mystring[stringno]) */
            RValue next = uwAdd(uwGet(ctx, UW_STRINGNO), RValue_makeInt32(1));
            RValue strings = uwGet(ctx, UW_MYSTRING);
            int32_t index = RValue_toInt32(next);
            if (strings.type != RVALUE_ARRAY || strings.array == NULL || GMLArray_height2D(strings.array) != 1 ||
                index < 0 || index >= GMLArray_length1D(strings.array)) return false;
            RValue page = GMLArray_get(strings.array, index);
            if (page.type != RVALUE_STRING || page.string == NULL) return false;
            if (run) {
                uwSet(ctx, UW_STRINGNO, next);
                RValue argument = uwPushed(page);
                RValue replaced = VM_callCodeIndex(ctx, uwReplaceButtons, &argument, 1);
                uwSet(ctx, UW_ORIGINAL, replaced);
                RValue_free(&replaced);
                uwSet(ctx, UW_STRINGPOS, RValue_makeReal(0));
                uwSet(ctx, UW_MYX, uwGet(ctx, UW_WRITINGX));
                uwSet(ctx, UW_MYY, uwGet(ctx, UW_WRITINGY));
                VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_ALARM, "alarm", uwPushed(uwGet(ctx, UW_TEXTSPEED)), 0);
            }
            return true;
        } else {
            if (ch == '^') n = n + 1; /* "^0": the bytecode draws the "^" and steps over the 0 */
            if (run) uwLetter(ctx, self, ch);
        }
        n = n + 1;
    }
    return true;
}

static bool baseWriterDraw(VMContext *ctx) {
    Instance *self = ctx->currentCallFrame->self;
    Runner *runner = ctx->runner;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || runner == NULL || ctx->globalScopeInstance == NULL ||
        !isfinite(runner->mathEpsilon) || !uwResolve(ctx)) return false;
    /* Horizontal English text and an ordinary shake. */
    if (RValue_toBool(uwGet(ctx, UW_VTEXT))) return false;
    RValue language = uwGet(ctx, UW_LANGUAGE);
    if (language.type != RVALUE_STRING || language.string == NULL || strcmp(language.string, "en") != 0) return false;
    static const int numbers[] = { UW_WRITINGX, UW_WRITINGY, UW_WRITINGXEND, UW_VSPACING, UW_MYX, UW_MYY, UW_STRINGPOS,
                                   UW_SHAKE, UW_SPACING, UW_HSCALE, UW_VSCALE, UW_TYPER };
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++)
        if (!uwNumber(uwGet(ctx, numbers[i]))) return false;
    if (uwCompare(ctx, uwGet(ctx, UW_SHAKE), RValue_makeInt32(38)) > 0) return false;
    RValue original = uwGet(ctx, UW_ORIGINAL);
    if (original.type != RVALUE_STRING || original.string == NULL) return false;
    size_t size = strlen(original.string);
    if (size > 4096) return false;
    for (size_t i = 0; i < size; i++)
        if ((unsigned char) original.string[i] >= 0x80) return false;
    RValue stringpos = uwGet(ctx, UW_STRINGPOS);
    if (RValue_toReal(stringpos) > (GMLReal) size + 2) return false;
    /* The walk below reads originalstring through its own copy: the "%" ending replaces it. */
    char *text = safeStrdup(original.string);
    int32_t length = (int32_t) size;
    bool handled = uwWalk(ctx, self, text, length, stringpos, false);
    if (handled) {
        /* myx = writingx (vtext is 0); myy = writingy */
        uwSet(ctx, UW_MYX, uwGet(ctx, UW_WRITINGX));
        uwSet(ctx, UW_MYY, uwGet(ctx, UW_WRITINGY));
        uwWalk(ctx, self, text, length, stringpos, true);
    }
    free(text);
    return handled;
}
