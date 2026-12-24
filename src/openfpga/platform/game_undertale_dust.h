/* Native stand-ins for the dust a killed enemy turns into (see of_native.c).
 * Included by game_undertale.c only.
 *
 * obj_vaporized_new draws what is left of the enemy and reads four lines of
 * its picture a frame from a string with a letter per run of pixels, creating
 * an obj_whtpxlgrav for every two pixels (or every run, in a wide enemy). That
 * is thousands of operations a frame, and a particle's own Create and end add
 * a few each, over a hundred times a frame.
 *
 * Variables that only this event uses are left as the bytecode leaves them,
 * but not kept up in between: nothing else runs meanwhile but the particle's
 * Create, which doesn't look at them (dustResolve checks that it is that one). */

enum { DUST_DN, DUST_LINE, DUST_HT_A, DUST_HT_B, DUST_HT_C, DUST_WD, DUST_FINISHED, DUST_WW, DUST_MYCHAR, DUST_MYREAD, DUST_MYDATA,
       DUST_I, DUST_SPEC, DUST_BLK, DUST_MYVAPOR, DUST_VAR_COUNT };
static int32_t dustVars[DUST_VAR_COUNT];
enum { DUST_FN_SPRITE_PART, DUST_FN_SET_COLOR, DUST_FN_CREATE, DUST_FN_DESTROY, DUST_FN_RANDOM, DUST_FN_GRAVITY, DUST_FN_HSPEED, DUST_FN_KILL, DUST_FN_COUNT };
static BuiltinFunc dustFn[DUST_FN_COUNT];

enum { DUST_PARTICLE = 192, DUST_LINES = 4 };
#define DUST_PARTICLE_CREATE_LENGTH 96
#define DUST_PARTICLE_CREATE_HASH 0x5d231d8b3c761514ull

static bool dustResolve(VMContext *ctx) {
    if (dustResolved == 0) {
        static const char *const names[DUST_VAR_COUNT] = { "dn", "line", "ht_a", "ht_b", "ht_c", "wd", "finishedreading", "ww", "mychar", "myread",
                                                           "mydata", "i", "spec", "blk", "myvapor" };
        static const char *const functions[DUST_FN_COUNT] = { "draw_sprite_part_ext", "draw_set_color", "instance_create", "instance_destroy",
                                                              "random", "action_set_gravity", "action_set_hspeed", "action_kill_object" };
        const Runner *runner = ctx->runner;
        const DataWin *dw = ctx->dataWin;
        uint32_t length = 0;
        dustResolved = 1;
        for (int i = 0; i < DUST_VAR_COUNT; i++)
            if ((dustVars[i] = utScopedVarID(ctx, names[i], INSTANCE_SELF)) < 0) dustResolved = -1;
        for (int i = 0; i < DUST_FN_COUNT; i++)
            if ((dustFn[i] = VM_findBuiltin(ctx, functions[i])) == NULL) dustResolved = -1;
        if (dw->objt.count <= DUST_PARTICLE || dw->objt.objects[DUST_PARTICLE].name == NULL ||
            strcmp(dw->objt.objects[DUST_PARTICLE].name, "obj_whtpxlgrav") != 0 ||
            VM_codeHash(ctx, "gml_Object_obj_whtpxlgrav_Create_0", &length) != DUST_PARTICLE_CREATE_HASH || length != DUST_PARTICLE_CREATE_LENGTH)
            dustResolved = -1;
        /* A wide enemy's particles are sent event_user(0), which they don't have. */
        int32_t slot = EventSlotMap_lookup(&runner->eventSlotMap, EVENT_OTHER, OTHER_USER0), owner = -1;
        if (slot >= 0 && ResolvedEventTable_lookup(&runner->eventTable, DUST_PARTICLE, slot, &owner) >= 0) dustResolved = -1;
    }
    return dustResolved > 0;
}

/* The event counts in reals (pop.v.i makes one of a constant), all of them small whole numbers. */
static bool dustInt(Instance *self, int which, int32_t *out) {
    RValue value = Instance_getSelfVar(self, dustVars[which]);
    if (value.type != RVALUE_REAL || !(value.real >= -100000 && value.real <= 100000)) return false;
    *out = (int32_t) value.real;
    return (GMLReal) *out == value.real;
}

/* As pop.v.v stores the result of a calculation, and as pop.v.i stores a constant. */
static void dustSetInt(Instance *self, int which, int32_t number) {
    setNativeReal(self, dustVars[which], (GMLReal) number);
}

static void dustSetConstant(Instance *self, int which, int32_t number) {
    Instance_setSelfVar(self, dustVars[which], RValue_makeReal((GMLReal) number));
}

/* Where the event's letters start, if all it is going to read are plain ones up to the end of a line or of the picture. */
static const char *dustLetters(RValue data, int32_t read) {
    if (data.type != RVALUE_STRING || data.string == NULL || read < 0) return NULL;
    /* string_char_at counts characters: the same as bytes as long as there is only ASCII. */
    const signed char *text = (const signed char *) data.string;
    for (int32_t n = 0; n < read; n++) if (text[n] <= 0) return NULL;
    const signed char *next = text + read;
    for (int line = 0; line < DUST_LINES; line++) {
        while (*next > 0 && *next != '}' && *next != '~') next++;
        if (*next <= 0) return NULL;
        if (*next++ == '~') break;
    }
    return data.string + read;
}

/* obj_vaporized_new's Draw:
 *
 *     dn = 1
 *     ht_a = sprite_height - line * 2; ht_b = y + line * 2; ht_c = line * 2
 *     if (dn == 1) draw_sprite_part_ext(sprite_index, image_index, 0, ht_c, wd, ht_a, x, ht_b, image_xscale, image_yscale, 16777215, 1)
 *     if (finishedreading == 0) repeat (4) {
 *         ww = 0; mychar = "0"
 *         while (mychar != "}" && mychar != "~") {
 *             mychar = string_char_at(mydata, myread + 1)
 *             draw_set_color(0)
 *             if (ord(mychar) >= 84 && ord(mychar) <= 121) for (i = 0; i < ord(mychar) - 85; i += 1) ww += 2
 *             draw_set_color(16777215)
 *             if (ord(mychar) >= 39 && ord(mychar) <= 82) {
 *                 if (wd > 120 && spec == 0) {
 *                     blk = instance_create(x + ww, y + line * 2, 192)
 *                     blk.image_xscale = ord(mychar) - 40
 *                     with (blk) event_user(0)
 *                     ww += (ord(mychar) - 40) * 2
 *                 } else for (i = 0; i < ord(mychar) - 40; i += 1) { instance_create(x + ww, y + line * 2 + 2, 192); ww += 2 }
 *             }
 *             myread += 1
 *         }
 *         ww = 0; line += 1
 *         if (mychar == "~") { finishedreading = 1; instance_destroy(); exit }
 *         alarm[0] = 1 + myvapor
 *     } */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool dustDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    Runner *runner = ctx->runner;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || runner == NULL || !dustResolve(ctx)) return false;
    int32_t line, wide, finished, read = 0, spec = 0, vapor = 0;
    if (!dustInt(self, DUST_LINE, &line) || !dustInt(self, DUST_WD, &wide) || !dustInt(self, DUST_FINISHED, &finished)) return false;
    const char *letters = NULL;
    if (finished == 0) {
        if (!dustInt(self, DUST_MYREAD, &read) || !dustInt(self, DUST_SPEC, &spec) || !dustInt(self, DUST_MYVAPOR, &vapor)) return false;
        letters = dustLetters(Instance_getSelfVar(self, dustVars[DUST_MYDATA]), read);
        if (letters == NULL) return false;
    }

    GMLReal rest = RValue_toReal(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_HEIGHT, "sprite_height", -1)) - (GMLReal) (line * 2);
    GMLReal top = (GMLReal) self->y + (GMLReal) (line * 2);
    dustSetConstant(self, DUST_DN, 1);
    setNativeReal(self, dustVars[DUST_HT_A], rest);
    setNativeReal(self, dustVars[DUST_HT_B], top);
    dustSetInt(self, DUST_HT_C, line * 2);
    RValue part[12] = { RValue_makeInt32(self->spriteIndex), RValue_makeReal((GMLReal) self->imageIndex), RValue_makeInt32(0), RValue_makeInt32(line * 2),
                        RValue_makeInt32(wide), RValue_makeReal(rest), RValue_makeReal((GMLReal) self->x), RValue_makeReal(top),
                        RValue_makeReal((GMLReal) self->imageXscale), RValue_makeReal((GMLReal) self->imageYscale), RValue_makeInt32(16777215), RValue_makeInt32(1) };
    dustFn[DUST_FN_SPRITE_PART](ctx, part, 12);
    if (finished != 0) return true;

    RValue white = RValue_makeInt32(16777215); /* black before it, but nothing is drawn in between */
    dustFn[DUST_FN_SET_COLOR](ctx, &white, 1);
    bool runs = wide > 120 && spec == 0;
    int32_t i = -1; /* not set */
    GMLReal blk = 0;
    bool blkSet = false;
    char letter = '0';
    for (int n = 0; n < DUST_LINES && letter != '~'; n++) {
        int32_t across = 0; /* whole numbers throughout, however ww holds them */
        GMLReal y = (GMLReal) self->y + (GMLReal) (line * 2);
        do {
            letter = *letters++;
            read++;
            if (letter >= 84 && letter <= 121) {
                i = letter > 85 ? letter - 85 : 0;
                across += i * 2;
            } else if (letter >= 39 && letter <= 82) {
                int32_t length = letter - 40;
                if (runs) {
                    RValue args[3] = { RValue_makeReal((GMLReal) self->x + (GMLReal) across), RValue_makeReal(y), RValue_makeInt32(DUST_PARTICLE) };
                    blk = RValue_toReal(dustFn[DUST_FN_CREATE](ctx, args, 3));
                    blkSet = true;
                    Instance *created = Runner_findInstanceById(runner, (int32_t) blk);
                    if (created != NULL) VMBuiltins_setVariable(ctx, created, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", RValue_makeReal((GMLReal) length), -1);
                    across += length * 2;
                } else {
                    for (i = 0; i < length; i++) {
                        RValue args[3] = { RValue_makeReal((GMLReal) self->x + (GMLReal) across), RValue_makeReal(y + (GMLReal) 2), RValue_makeInt32(DUST_PARTICLE) };
                        dustFn[DUST_FN_CREATE](ctx, args, 3);
                        across += 2;
                    }
                }
            }
        } while (letter != '}' && letter != '~');
        line++;
        if (letter != '~') VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_ALARM, "alarm", RValue_makeInt32(1 + vapor), 0);
    }

    dustSetConstant(self, DUST_WW, 0);
    dustSetInt(self, DUST_LINE, line);
    dustSetInt(self, DUST_MYREAD, read);
    if (i == 0) dustSetConstant(self, DUST_I, 0);
    else if (i > 0) dustSetInt(self, DUST_I, i);
    if (blkSet) setNativeReal(self, dustVars[DUST_BLK], blk);
    char last[2] = { letter, '\0' };
    Instance_setSelfVar(self, dustVars[DUST_MYCHAR], RValue_makeString(last)); /* keeps a copy */
    if (letter == '~') {
        dustSetConstant(self, DUST_FINISHED, 1);
        dustFn[DUST_FN_DESTROY](ctx, NULL, 0);
    }
    return true;
}

/* obj_whtpxlgrav's Create: action_set_gravity(90, random(0.5) + 0.2); action_set_hspeed(random(4) - 2) */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool dustParticleCreate(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    if (ctx->runner == NULL || !dustResolve(ctx)) return false;
    RValue half = RValue_makeReal((GMLReal) 0.5), four = RValue_makeInt32(4);
    RValue gravity[2] = { RValue_makeInt32(90), RValue_makeUndefined() };
    gravity[1] = RValue_makeReal(RValue_toReal(dustFn[DUST_FN_RANDOM](ctx, &half, 1)) + (GMLReal) 0.2);
    dustFn[DUST_FN_GRAVITY](ctx, gravity, 2);
    RValue speed = RValue_makeReal(RValue_toReal(dustFn[DUST_FN_RANDOM](ctx, &four, 1)) - (GMLReal) 2);
    dustFn[DUST_FN_HSPEED](ctx, &speed, 1);
    return true;
}

/* Its end, when its animation is over or it has left the room: action_kill_object() */
static bool dustParticleEnd(VMContext *ctx) {
    if (ctx->runner == NULL || !dustResolve(ctx)) return false;
    dustFn[DUST_FN_KILL](ctx, NULL, 0);
    return true;
}
