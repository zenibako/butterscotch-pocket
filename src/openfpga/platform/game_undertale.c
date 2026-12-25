/*
 * Undertale: what the port does differently for it. See of_game.h.
 */

#include "of_game.h"
#include "of_hooks.h"
#include "of_buttons.h"
#include "sw_renderer.h"

#include <string.h>

#include "binary_utils.h"
#include "collision.h"
#include "gettime.h"
#include "of_perf.h"
#include "log.h"
#include "of_state_requests.h"

#if defined(USE_FLOAT_REALS) && !defined(OF_PC) && !defined(_GNU_SOURCE)
/* musl declares it only for _GNU_SOURCE. */
void sincosf(float, float *, float *);
#endif
#include "op.h"
#include "stb_ds.h"
#include "utils.h"
#include "vm_builtins.h"

extern bool swrSmoothMinify; /* The replacement pipe art requires half-size Speed rendering. */

/* Prompts beyond the ones of_strings.c renames for every game. */
static const OfStringPatch g_strings[] = {
    /* Papyrus's date. */
    { "\\XSTEP ONE..^1. PRESS&THE [ C ] KEY ON&YOUR KEYBOARD FOR&\"\\RDATING HUD\\X.\"/",
      "\\XSTEP ONE..^1. PRESS&THE " OF_ICON_X " BUTTON ON&YOUR POCKET FOR&\"\\RDATING HUD\\X.\"/" },
    { "\\XSTEP ONE..^1. PRESS&THE [ C ] KEY ON&YOUR KEYBOARD FOR&\"\\RFRIENDSHIP HUD\\X.\"/",
      "\\XSTEP ONE..^1. PRESS&THE " OF_ICON_X " BUTTON ON&YOUR POCKET FOR&\"\\RFRIENDSHIP HUD\\X.\"/" },
};

/* Undertale v1.08's instruction screen lists five keys from a table, the
 * last being "[Hold ESC] - Quit". A Pocket core is left from the Pocket's
 * own menu, which the game cannot describe, so the list is cut to four by
 * changing the count the screen's code loads. The patch is applied only if
 * that code is exactly the build it was written against. */
#define UNDERTALE_NAMING_SCRIPT "gml_Script_scr_namingscreen"
#define UNDERTALE_NAMING_LENGTH 12332u
#define UNDERTALE_NAMING_COUNT_AT 0x2A58u
#define UNDERTALE_PUSH_FIVE 0x840F0005u
#define UNDERTALE_PUSH_FOUR 0x840F0004u

static void patchInstructions(DataWin *dw) {
    if (dw->bytecodeBuffer == NULL) return;
    for (uint32_t i = 0; i < dw->code.count; i++) {
        CodeEntry *entry = &dw->code.entries[i];
        if (!entry->present || entry->name == NULL || strcmp(entry->name, UNDERTALE_NAMING_SCRIPT) != 0) continue;
        if (entry->length != UNDERTALE_NAMING_LENGTH) return;

        uint8_t *at = dw->bytecodeBuffer + (entry->bytecodeAbsoluteOffset - dw->bytecodeBufferBase) + UNDERTALE_NAMING_COUNT_AT;
        uint32_t word;
        memcpy(&word, at, sizeof(word));
        if (word != UNDERTALE_PUSH_FIVE) return;
        word = UNDERTALE_PUSH_FOUR;
        memcpy(at, &word, sizeof(word));
        logInfo("Strings: instruction screen shortened to four lines\n");
        return;
    }
}

/* The attack prompt's Z is artwork, not text. Keep its PRESS sprite and
 * replace the separate keycap with the positional confirm icon. */
static bool drawPressButton(VMContext *ctx) {
    Instance *self = ctx->currentCallFrame->self;
    Renderer *renderer = ctx->runner->renderer;
    if (self == NULL || renderer == NULL) return false;
    BuiltinFunc drawSelf = VM_findBuiltin(ctx, "draw_self");
    if (drawSelf == NULL) return false;
    drawSelf(ctx, NULL, 0);
    ofButtonDraw(renderer, OF_ICON_FIRST, (float)self->x - 10, (float)self->y - 2, 26, 0xffffff, 1);
    return true;
}

static void installPrompts(Runner *runner) {
    bool installed = VM_setNativeCode(runner->vmContext, "gml_Object_obj_pressZ_Draw_0",
                                     252, 0xb8d5cacb73e73f07ull, drawPressButton);
    logInfo("Buttons: attack prompt %s\n", installed ? "installed" : "left unchanged (different code)");
}

enum { PARTICLE_GOAL, PARTICLE_SIZE, PARTICLE_PHASE, PARTICLE_DIVISOR, PARTICLE_X_WAVE, PARTICLE_Y_WAVE, PARTICLE_FIELD_COUNT };
static int32_t particleVars[PARTICLE_FIELD_COUNT];

/* Each native's ids are looked up once per VM; these say whether they have
 * been, and forgetNativeVm clears them when the VM changes. The Flowey ones
 * belong to game_undertale_flowey.h, the snow patch's to
 * game_undertale_snowfloor.h. */
static bool particleVarsResolved;
static bool floweyStepVarsResolved;
static bool pipeVarsResolved;
static bool backdropVarsResolved;
static bool snowVarsResolved;
static bool gradientVarsResolved;
static bool bulletVarsResolved;
/* The id an event's own instructions use for a variable of this scope (self
 * or global): many names (i, j, xx...) are also some script's locals, whose
 * ids differ, so look them up in VARI by scope rather than by name alone.
 * -1 when the game has no such variable. */
static int32_t utScopedVarID(VMContext *ctx, const char *name, int32_t scope) {
    for (uint32_t v = 0; v < ctx->dataWin->vari.variableCount; v++) {
        const Variable *variable = &ctx->dataWin->vari.variables[v];
        if (variable->instanceType == scope && variable->varID >= 0 && variable->name != NULL && strcmp(variable->name, name) == 0)
            return variable->varID;
    }
    return -1;
}

static int floweyxStepResolved; /* game_undertale_floweyx.h: 0 not yet, 1 usable, -1 missing */
static int pipeExactResolved; /* game_undertale_pipes.h: 0 not yet, 1 usable, -1 missing */
static int barrierResolved; /* game_undertale_barrier.h: 0 not yet, 1 usable, -1 missing */
static int hotlandVarsResolved; /* game_undertale_hotland.h: 0 not yet, 1 usable, -1 missing built-ins */
static int dustResolved; /* game_undertale_dust.h: 0 not yet, 1 usable, -1 the particle differs */
static int writerVarsResolved; /* game_undertale_writer.h: 0 not yet, 1 usable, -1 the callees differ */
#ifndef ENABLE_VM_TRACING
static bool flipeyeSkippedReady;
static bool mouthSkippedReady;
static bool previewSkippedReady;
static bool leftEyeSkippedReady;
#endif

/* Variable ids the Speed decisions below look up (speedHalfBattle). */
static bool speedVarsResolved;
/* The data file battlePrefetch last checked its table against, and whether it fit:
 * forgotten with each VM, since a new data file may be loaded at the same address. */
static const DataWin *g_prefetchChecked;
static bool g_prefetchFits;
/* Whether battlePrefetch saw an encounter last time, whether it began with the
 * "!", and how many updates obj_battler has had so far. */
static bool g_encounterOn, g_encounterSeen;
static int g_heartUpdates;
/* Updates attackPrefetch still asks for its pictures (0: no attack lately). */
static int g_attackUpdates;

static void forgetNativeVm(void) {
    speedVarsResolved = false;
    g_prefetchChecked = NULL;
    g_encounterOn = g_encounterSeen = false;
    g_heartUpdates = 0;
    g_attackUpdates = 0;
    particleVarsResolved = false;
    floweyStepVarsResolved = false;
    pipeVarsResolved = false;
    backdropVarsResolved = false;
    snowVarsResolved = false;
    gradientVarsResolved = false;
    bulletVarsResolved = false;
    writerVarsResolved = 0;
    dustResolved = 0;
    barrierResolved = 0;
    hotlandVarsResolved = 0;
    pipeExactResolved = 0;
    floweyxStepResolved = 0;
#ifndef ENABLE_VM_TRACING
    flipeyeSkippedReady = false;
    mouthSkippedReady = false;
    previewSkippedReady = false;
    leftEyeSkippedReady = false;
#endif
}

static void setNativeReal(Instance *self, int32_t id, GMLReal number) {
    RValue value = RValue_makeReal(number);
    value.gmlStackType = GML_TYPE_VARIABLE; /* arithmetic result stored by pop.v.v */
    Instance_setSelfVar(self, id, value);
}

#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool orangeParticleStep(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || ctx->runner == NULL) return false;
    GMLReal epsilon = ctx->runner->mathEpsilon;
    if (!isfinite(epsilon) || epsilon < 0 || !isfinite(self->imageAlpha) ||
        !isfinite(self->x) || !isfinite(self->y)) return false;
    GMLReal alpha = (GMLReal)self->imageAlpha - (GMLReal)0.01;
    /* The interpreter handles the last step, including the destroy event
     * and the instructions that still run after it. */
    if ((GMLReal)(float)alpha - (GMLReal)0.01 < -epsilon) return false;

    if (!particleVarsResolved) {
        static const char *const names[PARTICLE_FIELD_COUNT] = { "goalsize", "size", "siner", "gg", "rr", "vv" };
        for (int i = 0; i < PARTICLE_FIELD_COUNT; i++) particleVars[i] = VM_getOrAllocateVarID(ctx, names[i]);
        particleVarsResolved = true;
    }
    GMLReal values[PARTICLE_FIELD_COUNT];
    for (int i = 0; i < PARTICLE_FIELD_COUNT; i++) {
        RValue value = Instance_getSelfVar(self, particleVars[i]);
        if (value.type != RVALUE_REAL || !isfinite(value.real)) return false;
        values[i] = value.real;
    }
    if (values[PARTICLE_DIVISOR] == 0) return false;
    GMLReal phase = values[PARTICLE_PHASE] + (GMLReal)1;
    GMLReal angle = phase / values[PARTICLE_DIVISOR];
    if (!isfinite(angle)) return false;

    /* Compare the rounded opcode results with the runner's GML epsilon.
     * The second test sees the size after the first update. */
    GMLReal goal = values[PARTICLE_GOAL], size = values[PARTICLE_SIZE];
    if (goal - (size + (GMLReal)0.1) > epsilon) {
        size += (GMLReal)0.03;
        setNativeReal(self, particleVars[PARTICLE_SIZE], size);
    }
    if (goal - (size - (GMLReal)0.1) < -epsilon) {
        size -= (GMLReal)0.03;
        setNativeReal(self, particleVars[PARTICLE_SIZE], size);
    }
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", RValue_makeReal(size), -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", RValue_makeReal(size), -1);
    self->imageAlpha = (float)alpha;
    setNativeReal(self, particleVars[PARTICLE_PHASE], phase);
#if defined(USE_FLOAT_REALS) && !defined(OF_PC)
    /* Without speed favoured, musl's sincosf: it reduces the angle once and
     * returns sinf's and cosf's exact results (checked bit for bit on 148
     * million arguments), each double maths in software on the Pocket's
     * single-precision FPU. With speed favoured (gmlFastTrig), fastSinCosf,
     * as GML's own sin and cos then are (real_type.h). */
    float sine, cosine;
    if (gmlFastTrig) fastSinCosf(angle, &sine, &cosine); // with speed favoured, as GML's sin and cos (real_type.h)
    else sincosf(angle, &sine, &cosine);
    GMLReal dx = sine * values[PARTICLE_X_WAVE];
    GMLReal dy = cosine * values[PARTICLE_Y_WAVE];
#else
    GMLReal dx = GMLReal_sin(angle) * values[PARTICLE_X_WAVE];
    GMLReal dy = GMLReal_cos(angle) * values[PARTICLE_Y_WAVE];
#endif
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_X, "x", RValue_makeReal((GMLReal)self->x + dx), -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_Y, "y", RValue_makeReal((GMLReal)self->y + dy), -1);
    return true;
}

static bool readNativeNumber(Instance *instance, int32_t id, GMLReal *out) {
    RValue value = Instance_getSelfVar(instance, id);
    if (value.type != RVALUE_REAL && value.type != RVALUE_INT32) return false;
    *out = RValue_toReal(value);
    return isfinite(*out);
}

#include "game_undertale_flowey.h"
#include "game_undertale_bullets.h"
#include "game_undertale_writer.h"
#include "game_undertale_hotland.h"
#include "game_undertale_pipes.h"
#include "game_undertale_floweyx.h"
#include "game_undertale_barrier.h"
#include "game_undertale_dust.h"

#ifndef ENABLE_VM_TRACING
static const OfNativeScript g_nativeScripts[] = {
    { "gml_Object_obj_floweyx_lefteye_Draw_0", FLOWEY_LEFT_EYE_DRAW_LENGTH, 0x1cd174a60c76f9a2ull, floweyLeftEyeDraw },
    { "gml_Object_obj_gigavine_preview_Draw_0", FLOWEY_PREVIEW_DRAW_LENGTH, 0xc4b29d651d8f182full, floweyVinePreviewDraw },
    { "gml_Object_obj_floweyx_flipeye_Draw_0", FLOWEY_FLIPEYE_DRAW_LENGTH, 0x2ffb1453038ba855ull, floweyFlipeyeDraw },
    { "gml_Object_obj_floweyx_mouth_Draw_0", FLOWEY_MOUTH_DRAW_LENGTH, 0xee4dc253c9466abbull, floweyMouthDraw },
    { "gml_Script_ossafe_fill_rectangle", 356, 0xb051b73858f42022ull, ossafeFillRectangle },
    { "gml_Script_scr_true_lavawaver", 472, 0x3df3bc26eab106f0ull, trueLavawaver },
    { "gml_Script_scr_colorcycle", 380, 0xa9e36243eb842707ull, colorCycleScript },
};
#endif

#include "game_undertale_snowfloor.h"

/* Asgore's backdrop (obj_purplegradienter's Draw) is ten translucent purple
 * bands stacked up from room_height, the bottom of the 4:3 view; the lowest
 * one, alpha 0.8 * amt, ends on row room_height. In a tall battle the frame
 * shows 48 more rows below that, which the game leaves black, so on those
 * frames the lowest band is carried on down to the frame's bottom first.
 * Then the event's own bytecode runs as always (false): every other frame,
 * and everything the event itself does, are unchanged. */
static int32_t g_gradientAmtVar;
static BuiltinFunc g_gradientSetAlpha, g_gradientSetColor, g_gradientRect;

static bool purpleGradientDraw(VMContext *ctx) {
    if (!ofPlatformTallFrame()) return false;
    Runner *runner = ctx->runner;
    Instance *self = ctx->currentCallFrame->self;
    if (runner == NULL || self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || runner->currentRoom == NULL) return false;
    if (!gradientVarsResolved) {
        g_gradientAmtVar = -1;
        for (uint32_t v = 0; v < ctx->dataWin->vari.variableCount; v++) {
            const Variable *variable = &ctx->dataWin->vari.variables[v];
            if (variable->instanceType == INSTANCE_SELF && variable->varID >= 0 && variable->name != NULL &&
                strcmp(variable->name, "amt") == 0) {
                g_gradientAmtVar = variable->varID;
                break;
            }
        }
        g_gradientSetAlpha = VM_findBuiltin(ctx, "draw_set_alpha");
        g_gradientSetColor = VM_findBuiltin(ctx, "draw_set_color");
        g_gradientRect = VM_findBuiltin(ctx, "draw_rectangle");
        gradientVarsResolved = true;
    }
    if (g_gradientAmtVar < 0 || g_gradientSetAlpha == NULL || g_gradientSetColor == NULL || g_gradientRect == NULL) return false;
    RValue amt = Instance_getSelfVar(self, g_gradientAmtVar);
    if (amt.type != RVALUE_REAL && amt.type != RVALUE_INT32 && amt.type != RVALUE_INT64) return false;
    GMLReal height = (GMLReal) runner->currentRoom->height, width = (GMLReal) runner->currentRoom->width;
    RValue alpha = RValue_makeReal((GMLReal) 0.8 * RValue_toReal(amt));
    RValue color = RValue_makeInt32(8388736);
    RValue rect[5] = { RValue_makeReal((GMLReal) -10), RValue_makeReal(height + 1), RValue_makeReal(width + 10),
                       RValue_makeReal(height + 48), RValue_makeInt32(0) };
    RValue r = g_gradientSetAlpha(ctx, &alpha, 1); RValue_free(&r);
    r = g_gradientSetColor(ctx, &color, 1); RValue_free(&r);
    r = g_gradientRect(ctx, rect, 5); RValue_free(&r);
    return false;
}

static const OfNativeCode g_natives[] = {
    { "gml_Object_obj_gigavine_Step_0", 540, 0x4097e114074c9429ull, floweyVineStep },
    { "gml_Object_obj_eyeshot_a_Step_0", 108, 0x18f12b40727b60b2ull, floweyEyeShotStep },
    { "gml_Object_obj_orangeparticle_Step_0", 392, 0x85cd9b4f052c0694ull, orangeParticleStep },
    { "gml_Object_obj_floweypipetest_Draw_0", 2292, 0xd060939f37f20db1ull, floweyPipeNative1 },
    { "gml_Object_obj_floweypipetest_2_Draw_0", 2496, 0xc784a157fab0292eull, floweyPipeNative2 },
    { "gml_Object_obj_floweypipetest_3_Draw_0", 2148, 0x543e2f97612cf23cull, floweyPipeNative3 },
    { "gml_Object_obj_mouthball_s_Step_0", 452, 0xed41368cbd8089a9ull, mouthballStep },
    { "gml_Object_obj_floweyx_flame_Step_0", 788, 0xc99bec699757fadeull, floweyxFlameStep },
    { "gml_Object_obj_flowey_bgdraw_Draw_0", 272, 0x746a6e5ff0305b36ull, floweyBackgroundMotion },
    { "gml_Object_obj_floweyarm_Draw_0", 1824, 0x92efb78232475f92ull, floweyIdleArm },
    { "gml_Object_obj_fleshface_Draw_0", 676, 0x8f63731ba96dfb2bull, floweyFleshFace },
    { "gml_Object_obj_sidestalk_Draw_0", 376, 0xe8f07e7abe5af547ull, floweySideStalk },
    { "gml_Object_obj_bgpipe_Draw_0", 964, 0x12bf9b0542ba714cull, floweyBackdropPipes },
    { "gml_Object_obj_vines_flowey_Draw_0", 704, 0xec70756e7a99f41aull, floweyBackdropVines },
    { "gml_Object_obj_snowfloor_Draw_0", 2204, 0x659c1fd61851691eull, snowfloorDraw },
    { "gml_Object_obj_purplegradienter_Draw_0", 492, 0x3a46160fc3dd0a81ull, purpleGradientDraw },
    { "gml_Object_obj_sinefire_asghelix_Step_0", 220, 0x34ec161a07d72856ull, asgoreHelixFireStep },
    { "gml_Object_obj_ultimatrail_Draw_0", 560, 0x65a2949cc271e155ull, ultimaTrailDraw },
    { "gml_Object_obj_base_writer_Draw_0", 9404, 0xc36549b7e68051f5ull, baseWriterDraw },
    { "gml_Object_obj_true_antiwaver_Draw_0", 348, 0x233883e26b9e4358ull, trueAntiwaverDraw },
    { "gml_Object_obj_true_lavawaver_Draw_0", 272, 0x6136b1a625b37187ull, trueLavawaverDraw },
    { "gml_Object_obj_conveyor_parent_Draw_0", 256, 0x058fd204046e62cfull, conveyorParentDraw },
    { "gml_Object_obj_glowparticle_1_Step_0", 268, 0xc7f35d3f3bfc82b2ull, glowParticleStep },
    { "gml_Object_obj_brightwaterfall_Draw_0", 1532, 0xb8da3b95213f236bull, brightWaterfallDraw },
    { "gml_Object_obj_cogsmall_Draw_0", 1068, 0xab12f483b4457cedull, cogSmallDraw },
    { "gml_Object_obj_hotland_bottomedge_Draw_0", 740, 0xce75633c263346b4ull, hotlandBottomEdgeDraw },
    { "gml_Object_obj_roundedge_Draw_0", 1476, 0x2bc50d62e8854b99ull, roundedgeDraw },
    { "gml_Object_obj_hotland_rededge_Draw_0", 400, 0xef418b7d0810b183ull, hotlandRedEdgeDraw },
    { "gml_Object_obj_bouncersteam_Step_0", 160, 0xaa3854a5bc18ddb1ull, bouncerSteamStep },
    { "gml_Object_obj_bounceright_Step_0", 1300, 0x5c4848169a0625edull, bounceRightStep },
    { "gml_Object_obj_steamplume2_Step_0", 208, 0xb89ba253346d9257ull, steamPlumeStep },
    { "gml_Object_obj_finalbarrier_Draw_0", 156, 0x327f20f73ff47280ull, finalBarrierDraw },
    { "gml_Object_obj_vaporized_new_Draw_0", 1304, 0x9fe2320b71996952ull, dustDraw },
    { "gml_Object_obj_whtpxlgrav_Create_0", DUST_PARTICLE_CREATE_LENGTH, DUST_PARTICLE_CREATE_HASH, dustParticleCreate },
    { "gml_Object_obj_whtpxlgrav_Other_7", 12, 0x8d98c0c4905718a9ull, dustParticleEnd },
    { "gml_Object_obj_whtpxlgrav_Other_0", 12, 0x8d98c0c4905718a9ull, dustParticleEnd },
};

/* Save states (of_state_requests.c) are taken anywhere the runner can store
 * exactly (Runner_snapshotCheck refuses the rest): the overworld, the game's
 * own menus, dialogue, battles, cutscenes, and the intro, title and naming
 * screens. A battle keeps the room it left as persistent saved state, which
 * snapshots carry since revision 6. Cutscenes used to be refused; restores
 * inside Papyrus's first scene (obj_papyrus1, the earliest that sets
 * obj_mainchara.cutscene) were checked exactly, as Deltarune's were. */
static const char *savestateReason(Runner *r) {
    if (r->dataWin->gen8.wadVersion != 16 || strcmp(r->dataWin->gen8.name, "UNDERTALE"))
        return "Unsupported game version";
    return NULL;
}

#include "game_undertale_bench.h"

static void battleUiInstall(Runner *runner) {
    SWRenderer_setFloweySpeedAssets(runner->renderer);
    /* Asriel's backdrops (battlegroups 255 and 256) are built each frame from translucent pieces of this one
     * picture; the renderer gathers them (layer batches). Off with the native stand-ins, to compare frames. */
    static const char *const layered[] = { "spr_asrielbg" };
    bool gather = true;
#ifdef OF_PC
    gather = getenv("BS_NO_NATIVE") == NULL;
#endif
    SWRenderer_setLayerBatchSprites(runner->renderer, layered, gather ? sizeof(layered) / sizeof(layered[0]) : 0);
    static const char *const sprites[] = {
        "spr_fightbt", "spr_fightbt_ja", "spr_fightbt_hollow", "spr_fightbt_hollow_ja",
        "spr_itembt", "spr_itembt_ja", "spr_itembt_hollow", "spr_itembt_hollow_ja",
        "spr_sparebt", "spr_sparebt_ja", "spr_sparebt_bandage", "spr_sparebt_bandage_ja",
        "spr_talkbt", "spr_talkbt_ja", "spr_talkbt_hollow", "spr_talkbt_hollow_ja",
        "spr_actbt_center", "spr_actbt_center_ja", "spr_actbt_center_hole", "spr_actbt_center_hole_ja",
        "spr_fightbt_center", "spr_fightbt_center_ja"
    };
    static const char *const fonts[] = {
        "fnt_curs", "fnt_plain", "fnt_plainbig", "fnt_comicsans", "fnt_papyrus",
        "fnt_ja_curs", "fnt_ja_plain", "fnt_ja_plainbig", "fnt_ja_plainsmall",
        "fnt_ja_comicsans", "fnt_ja_comicsans_big", "fnt_ja_papyrus", "fnt_ja_papyrus_btl"
    };
    SWRenderer_setContrastAssets(runner->renderer, sprites, sizeof(sprites) / sizeof(sprites[0]),
                                fonts, sizeof(fonts) / sizeof(fonts[0]));
    // Battle stats use white fnt_curs; the HP label is a transparent-ink sprite.
    static const char *const glyphSprites[] = { "spr_hpname", "spr_krmeter" };
    static const char *const whiteFonts[] = { "fnt_curs", "fnt_ja_curs" };
    SWRenderer_setContrastGlyphAssets(runner->renderer, glyphSprites, sizeof(glyphSprites) / sizeof(glyphSprites[0]),
                                     whiteFonts, sizeof(whiteFonts) / sizeof(whiteFonts[0]));
}

static bool battleUiActive(Runner *runner) {
    bool enabled = false;
    static const char *const rooms[] = {
        "room_battle", "room_floweybattle", "room_fastbattle", "room_storybattle",
        "room_fire_core_freebattle", "room_floweyx"
    };
    if (runner->currentRoom != NULL && runner->currentRoom->name != NULL) {
        for (unsigned i = 0; i < sizeof(rooms) / sizeof(rooms[0]); ++i)
            enabled |= strcmp(runner->currentRoom->name, rooms[i]) == 0;
    }
    return enabled;
}

/* The battles Speed mode keeps at half size (speedHalfBattle), as
 * global.battlegroup values: 85, which held 27 updates/s at full size on the
 * Pocket (os20 at 95 MHz, 2026-12-24, drawing skipped as Speed does), and
 * Asgore (101) and Asriel (256), whose attacks take 70 ms a frame and more.
 * The 33 others measured that day held 28.9 or more, leaving out stalls, over
 * their first turns, and moved off the list. Battles in the other battle rooms
 * follow g_speedFullBattleRooms below. */
static const int16_t g_speedHalfBattles[] = { 85, 101, 256 };

/* The ids those decisions read, found again for each VM (forgetNativeVm) and data file. */
static int32_t g_speedGroupVar, g_floweyPlotVar, g_encounterObject, g_battlerObject, g_prefetchCharaObject, g_attackObject, g_floweyVineObject;
static int32_t g_attackSprites[2]; /* the damage digits and the dust's particle (attackPrefetch) */
static const void *g_speedObjectsOf;

static void resolveSpeedVars(Runner *runner) {
    if (!speedVarsResolved) {
        VMContext *ctx = runner->vmContext;
        g_speedGroupVar = VM_getOrAllocateVarID(ctx, "battlegroup");
        g_floweyPlotVar = VM_getOrAllocateVarID(ctx, "fplot");
        speedVarsResolved = true;
    }
    if (g_speedObjectsOf != runner->dataWin) {
        g_encounterObject = g_battlerObject = g_prefetchCharaObject = g_attackObject = g_floweyVineObject = -1;
        for (uint32_t i = 0; i < runner->dataWin->objt.count; i++) {
            const char *name = runner->dataWin->objt.objects[i].name;
            if (name != NULL && strcmp(name, "obj_battleblcon") == 0) g_encounterObject = (int32_t) i;
            if (name != NULL && strcmp(name, "obj_battler") == 0) g_battlerObject = (int32_t) i;
            if (name != NULL && strcmp(name, "obj_mainchara") == 0) g_prefetchCharaObject = (int32_t) i;
            if (name != NULL && strcmp(name, "obj_target") == 0) g_attackObject = (int32_t) i;
            if (name != NULL && strcmp(name, "obj_gigavine") == 0) g_floweyVineObject = (int32_t) i;
        }
        g_attackSprites[0] = g_attackSprites[1] = -1;
        for (uint32_t i = 0; i < runner->dataWin->sprt.count; i++) {
            const char *name = runner->dataWin->sprt.sprites[i].name;
            if (name != NULL && strcmp(name, "spr_dmgnum_o") == 0) g_attackSprites[0] = (int32_t) i;
            if (name != NULL && strcmp(name, "spr_pixwht") == 0) g_attackSprites[1] = (int32_t) i;
        }
        g_speedObjectsOf = runner->dataWin;
    }
}

/* Battle rooms other than room_battle that Speed draws at full size: Flowey's
 * first fight (and the lab/quiz encounters that share its room), New Home's
 * story battles and the overworld hazards' quick hits. All are light; the first
 * Flowey fight is 12.8 ms a frame at full size on os20 (simulated). The rest,
 * room_floweyx (Photoshop Flowey) above all, stay at half size. */
static const char *const g_speedFullBattleRooms[] = {
    "room_floweybattle", "room_storybattle", "room_fastbattle",
};

static bool speedHalfBattle(Runner *runner) {
    if (runner->currentRoom == NULL || runner->currentRoom->name == NULL) return true;
    for (unsigned i = 0; i < sizeof(g_speedFullBattleRooms) / sizeof(g_speedFullBattleRooms[0]); ++i)
        if (strcmp(runner->currentRoom->name, g_speedFullBattleRooms[i]) == 0) return false;
    if (strcmp(runner->currentRoom->name, "room_battle") != 0 || runner->dataWin == NULL)
        return true;
    VMContext *ctx = runner->vmContext;
    if (ctx == NULL || ctx->globalScopeInstance == NULL) return true;
    resolveSpeedVars(runner);
    RValue group = Instance_getSelfVar(ctx->globalScopeInstance, g_speedGroupVar);
    int id = (int) RValue_toReal(group);
    for (unsigned i = 0; i < sizeof(g_speedHalfBattles) / sizeof(g_speedHalfBattles[0]); ++i)
        if (g_speedHalfBattles[i] == id) return true;
    return false;
}

/* Battles drawn at 640x576 at 10:9 full screen (tallBattle): the ones that
 * draw something worth seeing above their 4:3 view, from a survey of all 53
 * battle groups (global.battlegroup values): damage numbers 4:3 clips (22
 * Toriel, 31, 36, 59), Undyne's grid (47), smoke and things arriving from
 * above (5, 50, 51, 77, 79, 81, 87, 88, 89, 92, 101, 135, 256). The rows
 * below the menu remain visible, including attacks passing under the buttons. */
static const int16_t g_tallBattles[] = {
    5, 22, 31, 36, 47, 50, 51, 59, 77, 79, 81, 87, 88, 89, 92, 101, 135, 256
};

static bool tallBattle(Runner *runner) {
    if (runner->currentRoom == NULL || runner->currentRoom->name == NULL ||
        strcmp(runner->currentRoom->name, "room_battle") != 0 || runner->dataWin == NULL) return false;
    VMContext *ctx = runner->vmContext;
    if (ctx == NULL || ctx->globalScopeInstance == NULL) return false;
    resolveSpeedVars(runner);
    int id = (int) RValue_toReal(Instance_getSelfVar(ctx->globalScopeInstance, g_speedGroupVar));
    for (unsigned i = 0; i < sizeof(g_tallBattles) / sizeof(g_tallBattles[0]); ++i)
        if (g_tallBattles[i] == id) return true;
    return false;
}

static bool numeric(RValue value) {
    return value.type == RVALUE_REAL || value.type == RVALUE_INT32 || value.type == RVALUE_INT64;
}

/* battlePrefetch: an overworld encounter makes obj_battleblcon (the "!") with
 * global.battlegroup set. About 19 updates later it hands over to obj_battler
 * (the black screen and the blinking heart, then obj_transheart, the heart
 * falling to the FIGHT button), and about 30 after that the game is in
 * room_battle. A story battle makes obj_battler itself, without the "!". From
 * the "!" or obj_battler until then, outside a battle room, the battle's
 * entries are the ones the table gives: the items nearly every battle draws,
 * and that battlegroup's own, which take in its first enemy speech bubble's
 * sprite and font however late that bubble comes; the sounds nearly every
 * battle plays in its first turns (menu, slash, hits), and the battle's own
 * first sounds (its monster's hurt sound) and that bubble's (its voice), by
 * name. All in order of first use. The table holds TPAG indices
 * of the data file it was recorded from; where three of them are not the same
 * items, nothing is loaded ahead, sounds included. */
#include "game_undertale_prefetch.h"
static int32_t g_prefetchSoundIndex[sizeof(g_prefetchSoundNames) / sizeof(g_prefetchSoundNames[0])];

/* The short sounds Photoshop Flowey's fight plays up to its first weapon interlude, that one's two
 * and the next attacks' snd_buzzing, about in order of first play (see g_floweyFightItems). */
static const char *const g_floweyFightSoundNames[] = {
    "mus_repeat_1", "mus_sfx_segapower", "mus_sfx_a_target", "snd_elecdoor_open", "snd_spearrise", "mus_sfx_yowl",
    "snd_flameloop", "snd_hurt1_c", "snd_instanoise", "snd_shakerbreaker", "snd_elecdoor_close", "mus_sfx_rainbowbeam_1",
    "mus_f_alarm", "mus_f_endnote", "snd_buzzing", "mus_repeat_2",
};
#define FLOWEY_FIGHT_SOUNDS (sizeof(g_floweyFightSoundNames) / sizeof(g_floweyFightSoundNames[0]))
static int32_t g_floweyFightSounds[FLOWEY_FIGHT_SOUNDS]; /* SOND indices, or -1 */

/* And those it plays after that: hits, weapon parts, later attacks, the finale and the ending. */
static const char *const g_floweyLaterSoundNames[] = {
    "snd_laz_c", "snd_damage_c", "mus_sfx_oh", "mus_f_noise", "snd_nosound", "snd_break2_c", "snd_heal_c",
    "snd_bombfall", "snd_bombsplosion", "mus_sfx_generate", "snd_impact", "mus_sfx_a_bullet", "snd_swallow",
    "snd_heavydamage", "mus_sfx_ted", "mus_f_destroyed", "mus_f_glock", "mus_f_destroyed3", "mus_f_orchhit",
    "snd_break1_c", "snd_floweytalk2",
};
#define FLOWEY_LATER_SOUNDS (sizeof(g_floweyLaterSoundNames) / sizeof(g_floweyLaterSoundNames[0]))
static int32_t g_floweyLaterSounds[FLOWEY_LATER_SOUNDS]; /* SOND indices, or -1 */

/* The SOND index of the sound of that name, or -1. */
static int32_t soundNamed(const DataWin *dw, const char *wanted) {
    for (uint32_t s = 0; s < dw->sond.count; ++s) {
        const char *name = dw->sond.sounds[s].name;
        if (name != NULL && strcmp(name, wanted) == 0) return (int32_t) s;
    }
    return -1;
}

static bool prefetchTableFits(const DataWin *dw) {
    if (g_prefetchChecked != dw) {
        g_prefetchChecked = dw;
        g_prefetchFits = true;
        for (size_t i = 0; i < sizeof(g_prefetchCheck) / sizeof(g_prefetchCheck[0]); ++i) {
            const int16_t *c = g_prefetchCheck[i];
            const TexturePageItem *item = (uint32_t) c[0] < dw->tpag.count ? &dw->tpag.items[c[0]] : NULL;
            g_prefetchFits &= item != NULL && item->texturePageId == c[1] && item->sourceWidth == c[2] &&
                              item->sourceHeight == c[3];
        }
        if (!g_prefetchFits) logInfo("Prefetch: this data file's textures are not the ones its table was made for; none loaded ahead\n");
        /* The table names its sounds; one this file does not have is left out. */
        for (size_t i = 0; i < sizeof(g_prefetchSoundNames) / sizeof(g_prefetchSoundNames[0]); ++i)
            g_prefetchSoundIndex[i] = g_prefetchFits ? soundNamed(dw, g_prefetchSoundNames[i]) : -1;
        for (size_t i = 0; i < FLOWEY_FIGHT_SOUNDS; ++i)
            g_floweyFightSounds[i] = g_prefetchFits ? soundNamed(dw, g_floweyFightSoundNames[i]) : -1;
        for (size_t i = 0; i < FLOWEY_LATER_SOUNDS; ++i)
            g_floweyLaterSounds[i] = g_prefetchFits ? soundNamed(dw, g_floweyLaterSoundNames[i]) : -1;
    }
    return g_prefetchFits;
}

static bool instanceOf(const Runner *runner, int32_t object) {
    for (ptrdiff_t i = 0; object >= 0 && i < arrlen(runner->instances); ++i) {
        const Instance *instance = runner->instances[i];
        if (instance != NULL && instance->active && !instance->destroyed && instance->objectIndex == object) return true;
    }
    return false;
}

/* obj_battler's updates before room_battle: the black screen and the blinking
 * heart, then obj_transheart's fall. Its alarm 2 is set to 30 as it is made,
 * then 2 more to room_goto (desktop, room 57 and the Ruins, 2026-11-15: 30
 * updates from the "!"'s hand-over to room_battle). */
#define UT_HEART_UPDATES 30

/* An encounter starts with obj_battleblcon, which hands over to obj_battler,
 * or with obj_battler alone: a story battle's start (Toriel, Papyrus, the
 * Snowdin dogs, Undyne, Mettaton, Asgore...; 36 objects of the game make it
 * directly after setting global.battlegroup). It goes on while either is there;
 * obj_battler destroys itself at the room's end. Into left: -1 while the "!"
 * is up, then the updates obj_battler has left. */
static bool encounterGoingOn(Runner *runner, int *left) {
    bool was = g_encounterOn;
    g_encounterOn = false;
    if (runner->dataWin == NULL || battleUiActive(runner)) return false;
    VMContext *ctx = runner->vmContext;
    if (ctx == NULL || ctx->globalScopeInstance == NULL) return false;
    resolveSpeedVars(runner);
    if (instanceOf(runner, g_encounterObject)) {
        if (!was) g_encounterSeen = true;
        g_heartUpdates = 0;
        *left = -1;
    } else if (instanceOf(runner, g_battlerObject)) {
        if (!was) g_encounterSeen = false;
        if (!was) g_heartUpdates = 0;
        *left = UT_HEART_UPDATES - g_heartUpdates++;
        if (*left < 1) *left = 1;
    } else {
        return false;
    }
    g_encounterOn = true;
    return true;
}

/* One of the table's lists for a merge: entries[i] at at[i], in order of at. */
typedef struct {
    const void *entries;
    const uint16_t *at;
    unsigned next, count;
    bool sounds;
} PrefetchList;

static int32_t prefetchListEntry(const PrefetchList *list) {
    if (!list->sounds) return ((const int16_t *) list->entries)[list->next];
    int32_t sound = g_prefetchSoundIndex[((const uint8_t *) list->entries)[list->next]];
    return sound < 0 ? 0 : OF_PREFETCH_SOUND(sound);
}

/* roomAheadPrefetch: entering Snowdin Town (room 68) cold draws 31 texture
 * items on its first frame, about 1.3 s of card reads on the Pocket (BsTown3,
 * 2026-11-22: 73 reads of 571 KB in 1.0 s for the 22 it timed, about half the
 * card's speed in 1 MB reads), all in the one update. They are read while the
 * player is still on the bridge before it (room 67, whose east door leads
 * there), in the background and in spare time, as the common battle textures
 * are: the TPAG indices below, in order of first use, recorded on desktop with
 * BS_ITEM_LOG from --bench-town's cold jump. A data file whose three checked
 * items are other items gets none. Nothing drawn changes, only when the reads
 * happen; without a frame limit (desktop runs, the benchmark) nothing is
 * loaded ahead, as for the battle textures' warm-up. */
static const int16_t g_townEntryItems[] = {
    6494, 6379, 6358, 3148, 3383, 6373, 6363, 6362, 6361, 6481, 4612, 3088, 4860, 3114, 4573, 3081,
    3126, 3151, 3098, 5058, 3158, 3213, 3163, 4723, 3175, 3699, 3140, 3091, 2892, 3179, 3249,
};
static const int16_t g_townEntryCheck[][4] = { { 6494, 10, 653, 240 }, { 6379, 6, 186, 1500 }, { 3158, 10, 212, 203 } };
#define UT_ROOM_DANGERBRIDGE 67

static int roomAheadPrefetch(Runner *runner, int32_t *entries, int max, int *battle, int *left) {
    if (runner->currentRoomIndex != UT_ROOM_DANGERBRIDGE) return 0;
    const DataWin *dw = runner->dataWin;
    for (size_t i = 0; i < sizeof(g_townEntryCheck) / sizeof(g_townEntryCheck[0]); ++i) {
        const int16_t *c = g_townEntryCheck[i];
        const TexturePageItem *item = (uint32_t) c[0] < dw->tpag.count ? &dw->tpag.items[c[0]] : NULL;
        if (item == NULL || item->texturePageId != c[1] || item->sourceWidth != c[2] || item->sourceHeight != c[3]) return 0;
    }
    int count = 0;
    for (size_t i = 0; i < sizeof(g_townEntryItems) / sizeof(g_townEntryItems[0]) && count < max; ++i)
        entries[count++] = g_townEntryItems[i];
    *battle = OF_PREFETCH_ROOM;
    *left = -1;
    return count;
}

/* floweyOpeningPrefetch: Photoshop Flowey's room (room_floweyx) draws its
 * opening on its first frames: the composite fades in two updates after the
 * room starts, so it reads every one of its textures from the card then. On
 * the Pocket, in Speed, the fade's 11 updates took 1,181 ms, one of them
 * 1,169 ms, for 50 reads (new-5ba66e54, 2026-12-23). In the
 * game his room is entered only from his fake opening (room_f_start,
 * room_f_intro's 370 updates of pictures and text, room_f_menu, room_f_room's
 * walk to the save point), which draws little. So while it is up, the
 * opening's textures are read in the background and loaded in spare time,
 * as the room before Snowdin Town reads the town's: the items drawn from the
 * room's start to the end of the TV's laugh (213 updates), in order of first
 * use, recorded on desktop with BS_ITEM_LOG from --bench-flowey-smooth and
 * --bench-flowey. Speed draws 38 of them (2.0 MB). Accuracy draws 90 (8.0 MB),
 * nearly all its other ones spr_sidestalk's frames, which Speed holds instead.
 * Into free room only, as every prefetch: nothing cached is given up for them.
 * A data file whose three checked items are other items gets none. Nothing
 * drawn changes, only when the reads happen; without a frame limit (desktop
 * runs, the smooth benchmarks) nothing is loaded ahead. --no-flowey-preload
 * (desktop: BS_FLOWEY_PRELOAD=0) turns it off. */
static const int16_t g_floweyOpeningSpeed[] = {
    6112, 6055, 5555, 5566, 5253, 5488, 5284, 5612, 5455, 5142, 5324, 5242, 5570, 5237, 5249, 5450,
    5254, 5468, 5238, 5108, 5223, 5463, 5594, 5102, 5243, 5374, 5427, 5479, 5520, 5568, 5625, 5308,
    5313, 5680, 5732, 5782, 5270, 5835,
};
static const int16_t g_floweyOpeningAccuracy[] = {
    6112, 6055, 5555, 5566, 5253, 5142, 5488, 5284, 5612, 5324, 5455, 5242, 5570, 5237, 5249, 5450,
    5254, 5468, 5238, 5108, 5589, 5223, 5463, 5594, 5102, 5243, 5350, 5374, 5404, 5412, 5420, 5427,
    5436, 5446, 5454, 5460, 5469, 5479, 5487, 5493, 5498, 5504, 5514, 5520, 5527, 5536, 5543, 5550,
    5559, 5568, 5575, 5587, 5596, 5606, 5615, 5625, 5638, 5308, 5643, 5654, 5313, 5663, 5670, 5680,
    5688, 5695, 5703, 5714, 5723, 5732, 5741, 5751, 5759, 5766, 5775, 5782, 5790, 5270, 5279, 5287,
    5295, 5303, 5314, 5332, 5341, 5358, 5366, 5384, 5394, 5835,
};
/* Of the Speed items, those drawn at half size from copies made at their first draw (see
 * SWRenderer_floweyAheadNext), recorded on desktop from --bench-flowey-smooth: these copies, the
 * rear pipes' backdrop, the stalks' eye pipes and the arm's and TV case's rows are made ahead too,
 * once the items are in. On the Pocket the first fade's update drew for 190 ms against 51 the
 * second time, nothing read (BsFlowey2, 2026-12-24); on desktop those first-use copies are all
 * that update makes that the second time does not. */
static const int32_t g_floweyOpeningHalves[] = {
    6112, 6055, 5324, 5242, 5570, 5237, 5249, 5450, 5254, 5468, 5238, 5108, 5223, 5102, 5243, 5374,
    5427, 5479, 5520, 5568, 5625, 5680, 5732, 5782, 5270,
};
/* At the start of his fight proper (233 updates into his room, the TV's next picture), this TV
 * frame was read at its first draw: on the Pocket that update took 176 ms, 33 of them the frame and
 * 114 a sound, mus_repeat_1 (BsFlowey2, 2026-12-24): it is music, but at 80 KB short enough for a
 * first play to read whole. It plays there when the fight is taken up again at some checkpoints (as
 * the benchmark does); a first fight opens with streamed music and plays it about two minutes in.
 * Both are read ahead after the opening's items, in either mode. */
#define FLOWEY_FIGHT_ITEM 5677
/* The rest of what Speed draws up to the first weapon interlude and the opening does not: the TV's
 * faces, which come in any order, his eyes, vines and mouth, the laugh of a first fight, and last the
 * flamethrower's. Read at their first draws, each took the Pocket 25 to 70 ms, 14 times in the
 * benchmark's vine part (BsFlowey2, 2026-12-24). Recorded on desktop with BS_ITEM_LOG over 104 runs
 * (first fights and every checkpoint), 1.6 MB as Speed keeps them. They are read after the
 * opening's items, with the fight's short sounds (g_floweyFightSoundNames) before the flames. What
 * the opening's time does not suffice for is read at its first use, as before. Accuracy, whose
 * opening takes four times the room, only gets the sounds. */
static const int16_t g_floweyFightItems[] = {
    5114, 5119, 5576, 5125, 5604, 5608, 5622, 5633, 5662, 5668, 5682, 5687, 5710, 5734, 5739, 5745,
    5788, 5824, 5613, 5628, 5639, 5692, 5716, 5749, 5792, 5619, 5658, 5673, 5704, 5727, 5784, 5456,
    5583, 5653, 5698, 5721, 5779, 5304, 5232, 5250, 5261, 6063, 6115, 5525, 5342, 5346, 5352, 6032,
    5648, 5753, 5758, 5764, 5768, 5772, 5518, 5402, 5408, 5497, 5503, 5508, 5512, 5517, 5523, 5528,
    5535, 5540, 5546, 5551, 5560, 5564, 5569, 5573,
};
static const int16_t g_floweyFlameItems[] = {
    6011, 6014, 6017, 6020, 6023, 5312, 6026, 5317, 6029, 5320, 6031, 5326, 6034, 5331, 5337, 5343,
    5348, 5353, 5356, 5363, 5369, 5373, 5379, 5385, 5391, 5396, 5399, 5403, 5409, 5413, 5419, 5424,
    5431, 5435, 5440, 5442, 5448, 5453, 5458, 5462, 5466,
};
/* What Speed draws after all that. The weapon parts come in a fixed order, but the attacks between
 * them are drawn by lot from nine, of which only four have pictures of their own, so all are read
 * while the first attacks go on (see floweyFightPrefetch): a hit's slash and digits, and the TV's
 * bright case after one in the finale; the warning, the souls' icons, the weapon parts and their
 * text (6531, the font's page); the flytrap and its flies, the slowest to read, the nuke, the teeth,
 * the pistols and fingers.
 * Recorded on desktop with BS_ITEM_LOG over whole fights and retries from every checkpoint
 * (2026-12-25): the attacks are 3.9 MB of it as Speed keeps them, and a fight's textures
 * never took more than 15.9 MB. */
static const int16_t g_floweyLaterItems[] = {
    6088, 6089, 6092, 6095, 6098, 6102, 83, 89, 112, 121, 126, 130, 108, 95, 97, 102,
    6076,
    5532, 6040, 6043, 6045, 6048, 6051, 6053, 5267, 5283, 5273, 6531, 5870, 5258, 5853, 5803, 5685,
    5335, 5340, 5807, 5372, 5377, 5381, 5386, 5691, 5701, 5705, 5697, 5847, 5360, 5327, 5252, 5798,
    5247, 5842,
    5406, 5426, 5735, 5445, 5746, 5461, 5757, 5477, 5767, 5491, 5781, 5499, 5791, 5800, 6071, 5796,
    6074, 6077, 5502, 5507, 6080, 5875, 5882, 5888, 5894, 5376, 5387, 5390, 5899, 5905, 5380, 5911,
    5916, 5484, 5397, 5471, 5451, 5437, 5416, 5805, 5808, 5813, 5817, 5821, 5826, 5830, 5834, 5839,
    5844, 5849, 5852, 5857, 5861, 5867,
    5361, 5831, 5837, 5845, 5855, 5865, 5874, 5885, 5895, 5906, 5918, 5927, 5937, 5946, 5956, 5963,
    5970, 5976,
    5132, 5263, 5605, 5926, 5931, 5936, 5940, 5945, 5951, 5954, 5958, 5961, 5964, 5968, 5971, 5974,
    5978, 5981, 5984, 5987, 5991, 5994, 5997, 6000, 6003, 6006, 6009, 6012, 6015, 6018, 6021, 6024,
    6027,
    5880, 5884, 5889, 5893, 5897, 5901, 5904, 5909, 5915, 5920, 5924, 5929, 5934, 5939, 5944, 5949,
    5953, 5955, 5959, 5962, 5965, 5969, 5972, 5975, 5355, 5977, 5980, 5983, 5986, 5990, 5993, 5996,
    5999, 6002, 6005, 6007, 6010, 6013, 6016, 6019, 6022, 6025, 6028, 6030, 6033, 6036, 6038, 6041,
    6044, 6047, 6050, 6052, 6054,
};
static const int16_t g_floweyOpeningCheck[][4] = {
    { 6055, 14, 354, 269 }, { 5324, 14, 360, 181 }, { 5835, 17, 80, 72 }, { FLOWEY_FIGHT_ITEM, 17, 90, 105 },
};

/* Whether the data file's items are the ones these tables were made for. */
static bool floweyTablesFit(const DataWin *dw) {
    for (size_t i = 0; i < sizeof(g_floweyOpeningCheck) / sizeof(g_floweyOpeningCheck[0]); ++i) {
        const int16_t *c = g_floweyOpeningCheck[i];
        const TexturePageItem *item = (uint32_t) c[0] < dw->tpag.count ? &dw->tpag.items[c[0]] : NULL;
        if (item == NULL || item->texturePageId != c[1] || item->sourceWidth != c[2] || item->sourceHeight != c[3]) return false;
    }
    return true;
}

/* Appends to entries what the fight draws and plays up to its first weapon part. */
static int floweyFightEntries(int32_t *entries, int count, int max) {
    if (count < max) entries[count++] = FLOWEY_FIGHT_ITEM;
    for (size_t i = 0; swrSmoothMinify && i < sizeof(g_floweyFightItems) / sizeof(g_floweyFightItems[0]) && count < max; ++i)
        entries[count++] = g_floweyFightItems[i];
    for (size_t i = 0; i < FLOWEY_FIGHT_SOUNDS && count < max; ++i)
        if (g_floweyFightSounds[i] >= 0) entries[count++] = OF_PREFETCH_SOUND(g_floweyFightSounds[i]);
    for (size_t i = 0; swrSmoothMinify && i < sizeof(g_floweyFlameItems) / sizeof(g_floweyFlameItems[0]) && count < max; ++i)
        entries[count++] = g_floweyFlameItems[i];
    return count;
}

#define FLOWEY_LATER_ATTACKS 51 /* where g_floweyLaterItems' attacks start */
#define FLOWEY_LATER_ITEMS ((int) (sizeof(g_floweyLaterItems) / sizeof(g_floweyLaterItems[0])))

/* Whether the fight goes on from a checkpoint whose first attacks are of those with pictures of
 * their own (global.fplot 2, 4 and 6; 3 and 5 start with the vines, 7 with the finale): those come
 * first then. */
static bool floweyAttacksFirst(Runner *runner) {
    if (runner->vmContext == NULL || runner->vmContext->globalScopeInstance == NULL) return false;
    resolveSpeedVars(runner);
    RValue plot = Instance_getSelfVar(runner->vmContext->globalScopeInstance, g_floweyPlotVar);
    if (!numeric(plot)) return false;
    int at = (int) RValue_toReal(plot);
    return at == 2 || at == 4 || at == 6;
}

/* Items from up to end of g_floweyLaterItems, in Speed. */
static int floweyLaterEntries(int32_t *entries, int count, int max, int from, int end) {
    for (int i = from; swrSmoothMinify && i < end && count < max; ++i) entries[count++] = g_floweyLaterItems[i];
    return count;
}

/* room_f_phrase, a taunt of 110 to 210 updates, takes the fake opening's place when the fight is
 * taken up again from a checkpoint; what it has no time for is left to floweyFightPrefetch. */
static int floweyOpeningPrefetch(Runner *runner, int32_t *entries, int max, int *battle, int *left) {
    const char *room = runner->currentRoom != NULL ? runner->currentRoom->name : NULL;
    if (room == NULL || (strcmp(room, "room_f_intro") != 0 && strcmp(room, "room_f_menu") != 0 &&
                         strcmp(room, "room_f_room") != 0 && strcmp(room, "room_f_phrase") != 0) ||
        !ofPlatformFloweyPreload() || !floweyTablesFit(runner->dataWin)) return 0;
    /* Speed's choice as the room will make it (Flowey's room is not a battle room). */
    const int16_t *list = swrSmoothMinify ? g_floweyOpeningSpeed : g_floweyOpeningAccuracy;
    size_t length = swrSmoothMinify ? sizeof(g_floweyOpeningSpeed) / sizeof(g_floweyOpeningSpeed[0])
                                    : sizeof(g_floweyOpeningAccuracy) / sizeof(g_floweyOpeningAccuracy[0]);
    int count = 0;
    for (size_t i = 0; i < length && count < max; ++i) entries[count++] = list[i];
    if (strcmp(room, "room_f_phrase") == 0 && floweyAttacksFirst(runner))
        count = floweyLaterEntries(entries, count, max, FLOWEY_LATER_ATTACKS, FLOWEY_LATER_ITEMS);
    count = floweyFightEntries(entries, count, max);
    if (swrSmoothMinify)
        ofPlatformPrefetchFloweyAhead(g_floweyOpeningHalves, (int) (sizeof(g_floweyOpeningHalves) / sizeof(g_floweyOpeningHalves[0])));
    *battle = OF_PREFETCH_ROOM;
    *left = -1;
    return count;
}

/* Of the later items, the ones whose half-size copies (see g_floweyOpeningHalves) take 7 ms or more of
 * an update on the Pocket, by desktop's count of their texels: the weapon parts' text (92 ms), what a
 * hit turns red in the finale (37), and the flytrap's arms and heads (up to 24). */
static const int32_t g_floweyFightHalves[] = {
    6531, 5406, 5426, 5445, 5461, 5477, 5491, 5499, 5781, 5791, 5875, 5882, 5888, 5894, 5899,
    5484, 5471, 5451, 5437, 5416, 5253, 5488, 5284,
};

/* In his room, once its opening frames are over: what the time before it did not suffice for, then
 * all that comes after the first weapon part. A first fight then has 800 updates before its first
 * attack, a retry 170. The fight leaves little spare time, so a piece every other update may run
 * past it (OF_PREFETCH_FIGHT). Accuracy only gets the sounds. */
#define FLOWEY_FIGHT_FROM 60 /* updates into his room; the fade ends at 14 */
static int g_floweyRoomUpdates;
static int floweyFightPrefetch(Runner *runner, int32_t *entries, int max, int *battle, int *left) {
    const char *room = runner->currentRoom != NULL ? runner->currentRoom->name : NULL;
    if (room == NULL || strcmp(room, "room_floweyx") != 0) {
        g_floweyRoomUpdates = 0;
        return 0;
    }
    if (g_floweyRoomUpdates < FLOWEY_FIGHT_FROM) {
        ++g_floweyRoomUpdates;
        return 0;
    }
    if (!ofPlatformFloweyPreload() || !floweyTablesFit(runner->dataWin)) return 0;
    bool attacksFirst = floweyAttacksFirst(runner); /* finds the ids too */
    int count = 0;
    if (attacksFirst) count = floweyLaterEntries(entries, count, max, FLOWEY_LATER_ATTACKS, FLOWEY_LATER_ITEMS);
    count = floweyFightEntries(entries, count, max);
    count = floweyLaterEntries(entries, count, max, 0, FLOWEY_LATER_ATTACKS);
    for (size_t i = 0; i < FLOWEY_LATER_SOUNDS && count < max; ++i)
        if (g_floweyLaterSounds[i] >= 0) entries[count++] = OF_PREFETCH_SOUND(g_floweyLaterSounds[i]);
    if (!attacksFirst) count = floweyLaterEntries(entries, count, max, FLOWEY_LATER_ATTACKS, FLOWEY_LATER_ITEMS);
    if (swrSmoothMinify)
        ofPlatformPrefetchFloweyAhead(g_floweyFightHalves, (int) (sizeof(g_floweyFightHalves) / sizeof(g_floweyFightHalves[0])));
    *battle = OF_PREFETCH_FIGHT;
    *left = instanceOf(runner, g_floweyVineObject) ? 0 : -1;
    return count;
}

/* The common battle items and sounds warmed in the overworld's spare time,
 * appended to entries after count. */
static int commonWarmup(int32_t *entries, int count, int max) {
    for (size_t i = 0; i < sizeof(g_prefetchCommon) / sizeof(g_prefetchCommon[0]) && count < max; ++i)
        entries[count++] = g_prefetchCommon[i];
    for (size_t i = 0; i < sizeof(g_prefetchCommonSounds) && count < max; ++i) {
        int32_t sound = g_prefetchSoundIndex[g_prefetchCommonSounds[i]];
        if (sound >= 0) entries[count++] = OF_PREFETCH_SOUND(sound);
    }
    return count;
}

/* attackPrefetch: an attack ends in the damage's digits and, if it kills, in
 * the enemy's dust, whose particles draw every frame of a 2x2 sprite. Each of
 * those pictures was read from the card at its first draw, 20 to 37 ms on the
 * Pocket (BsDust, 2026-12-24), as the encounter's table ends long before. The
 * attack's target (obj_target) comes up a second or more before either, so
 * they are loaded in the background from then on. Found by name, so for any
 * data file. A picture that is there already costs nothing. */
#define UT_ATTACK_UPDATES 90
static int attackPrefetch(Runner *runner, int32_t *entries, int max, int *battle, int *left) {
    resolveSpeedVars(runner);
    if (instanceOf(runner, g_attackObject)) g_attackUpdates = UT_ATTACK_UPDATES;
    if (g_attackUpdates == 0) return 0;
    --g_attackUpdates;
    *battle = OF_PREFETCH_ATTACK;
    *left = -1;
    const DataWin *dw = runner->dataWin;
    int count = 0;
    for (size_t n = 0; n < sizeof(g_attackSprites) / sizeof(g_attackSprites[0]); ++n) {
        if (g_attackSprites[n] < 0) continue;
        const Sprite *sprite = &dw->sprt.sprites[g_attackSprites[n]];
        for (uint32_t f = 0; f < sprite->textureCount && count < max; ++f)
            if (sprite->tpagIndices[f] >= 0) entries[count++] = sprite->tpagIndices[f];
    }
    return count;
}

static int battlePrefetch(Runner *runner, int32_t *entries, int max, int *battle, int *left) {
    if (runner->dataWin != NULL && runner->vmContext != NULL && battleUiActive(runner)) {
        g_encounterOn = false;
        /* Flowey's room counts as a battle, but none of an encounter's kind. */
        if (prefetchTableFits(runner->dataWin)) {
            int fight = floweyFightPrefetch(runner, entries, max, battle, left);
            if (fight > 0) return fight;
        }
        return attackPrefetch(runner, entries, max, battle, left);
    }
    g_attackUpdates = 0;
    g_floweyRoomUpdates = 0;
    bool encounter = encounterGoingOn(runner, left);
    if (!runner->dataWin || !runner->vmContext || !runner->vmContext->globalScopeInstance ||
        !prefetchTableFits(runner->dataWin)) return 0;
    if (!encounter) {
        // The common UI and sounds need no battlegroup prediction. Warm them
        // while the player is in the overworld, strictly in spare frame time.
        // Short story encounters then have their whole window for their own assets.
        int flowey = floweyOpeningPrefetch(runner, entries, max, battle, left);
        if (flowey > 0) return flowey;
        resolveSpeedVars(runner);
        if (!instanceOf(runner, g_prefetchCharaObject)) return 0;
        /* On the bridge before Snowdin Town, the town's first textures, then
         * the common warm-up as anywhere else: the next room's burst takes the
         * warm-up in, so the town, whose own burst is the warm-up, does not
         * read it again in its first steps (see OF_PREFETCH_ROOM). */
        int ahead = roomAheadPrefetch(runner, entries, max, battle, left);
        if (ahead > 0) return commonWarmup(entries, ahead, max);
        *battle = OF_PREFETCH_WARMUP;
        *left = -1;
        return commonWarmup(entries, 0, max);
    }
    VMContext *ctx = runner->vmContext;
    RValue group = Instance_getSelfVar(ctx->globalScopeInstance, g_speedGroupVar);
    if (!numeric(group)) return 0;
    int id = (int) RValue_toReal(group);
    *battle = id;
    /* The common items, the battle's own, the common sounds and the battle's
     * own sounds, merged by the update each is first used in; on a tie, items
     * first, as a battle's first frame draws them all. */
    PrefetchList lists[4] = {
        { g_prefetchCommon, g_prefetchCommonAt, 0, sizeof(g_prefetchCommon) / sizeof(g_prefetchCommon[0]), false },
        { g_prefetchItems, g_prefetchItemAt, 0, 0, false },
        { g_prefetchCommonSounds, g_prefetchCommonSoundAt, 0, sizeof(g_prefetchCommonSounds), true },
        { g_prefetchSounds, g_prefetchSoundAt, 0, 0, true },
    };
    bool known = false;
    for (size_t g = 0; g < sizeof(g_prefetchGroups) / sizeof(g_prefetchGroups[0]); ++g) {
        if (g_prefetchGroups[g].group != id) continue;
        lists[1].next = g_prefetchGroups[g].start;
        lists[1].count = g_prefetchGroups[g].start + g_prefetchGroups[g].count;
        known = true;
    }
    /* Without the "!", only a battle the table has: obj_battler with
     * battlegroup 200 (Undyne by the echo flower) starts none. */
    if (!known && !g_encounterSeen) return 0;
    for (size_t g = 0; g < sizeof(g_prefetchSoundGroups) / sizeof(g_prefetchSoundGroups[0]); ++g) {
        if (g_prefetchSoundGroups[g].group != id) continue;
        lists[3].next = g_prefetchSoundGroups[g].start;
        lists[3].count = g_prefetchSoundGroups[g].start + g_prefetchSoundGroups[g].count;
    }
    int count = 0;
    while (count < max) {
        PrefetchList *pick = NULL;
        for (int l = 0; l < 4; ++l)
            if (lists[l].next < lists[l].count && (pick == NULL || lists[l].at[lists[l].next] < pick->at[pick->next])) pick = &lists[l];
        if (pick == NULL) break;
        int32_t entry = prefetchListEntry(pick);
        ++pick->next;
        /* A sound this data file does not have, or one already listed (a voice
         * that is also common), is left out. */
        bool skip = pick->sounds && entry >= 0;
        for (int k = 0; k < count && !skip && entry < 0; ++k) skip = entries[k] == entry;
        if (!skip) entries[count++] = entry;
    }
    return count;
}

/* The battle tour over other battles (--bench-battles-list): each visit as the
 * tour makes its own (g_tourScript, g_tourJumps), 600 frames from the Ruins
 * room, so that a list of the tour's battles replays the tour exactly.
 *
 * An entry may name a window of its visit, "47:562-664": the battle is then
 * kept going until the window's end (Z every 40 frames with a direction
 * between, as before the 500th frame; HP topped up every 50), won there, and
 * left 100 frames later. Such a visit reports two sections: "s47", the visit
 * up to the window (with what followed the visit before it), and "b47", the
 * window alone, which has to be in room_battle. That reaches turns the 600
 * frames end before: Undyne's first green-soul attack (47:562-664; the stock
 * visit wins at 500), Asriel's background once it has faded in
 * (255:1000-1300), Asgore's fire helix (101:585-744). A list without windows
 * is unchanged. */
enum { TOUR_LIST_MAX = OF_BENCH_MAX_SECTIONS - 1, TOUR_VISIT = 600, TOUR_FIRST_VISIT = 1000,
       TOUR_WINDOW_MAX = 4000, TOUR_LIST_JUMPS = TOUR_LIST_MAX * 6 + 3 * (TOUR_WINDOW_MAX / 50 + 4) };
static char g_listScript[16384];
static OfJump g_listJumps[TOUR_LIST_JUMPS];
static OfBenchSection g_listSections[OF_BENCH_MAX_SECTIONS];
static char g_listNames[TOUR_LIST_MAX][32], g_listTags[TOUR_LIST_MAX][8], g_listSets[TOUR_LIST_MAX][80];
static char g_listSetupNames[TOUR_LIST_MAX][32], g_listSetupTags[TOUR_LIST_MAX][8];

static bool tourForList(const char *list, const char **script, const OfJump **jumps, int *jumpCount,
                        const OfBenchSection **sections, int *sectionCount) {
    /* The tour's walk to the first room; then each visit's moves, menu presses and confirms. */
    static const char prefix[] =
        "30:Z,100:Z,160:Z,220:Z,230:D,238:D,246:D,254:D,262:D,270:D,278:D,286:D,300:R,308:R,330:Z,370:R,380:Z,700:R*200";
    static const struct { int at; const char *key; } visit[] = {
        {30, "L*20"}, {60, "R*20"}, {160, "Z"}, {168, "U*20"}, {200, "Z"}, {208, "D*20"}, {240, "Z"}, {248, "L*20"},
        {280, "Z"}, {288, "R*20"}, {320, "Z"}, {328, "U*20"}, {360, "Z"}, {368, "D*20"}, {400, "Z"}, {408, "L*20"},
        {440, "Z"}, {448, "R*20"}, {480, "Z"}, {488, "U*20"}, {530, "Z"}, {545, "Z"}, {560, "Z"},
    };
    static const char *const moves[] = { "U*20", "D*20", "L*20", "R*20" };
    int ids[TOUR_LIST_MAX], from[TOUR_LIST_MAX], to[TOUR_LIST_MAX], count = 0, sectionsNeeded = 1;
    for (const char *p = list; *p != '\0';) {
        char *end;
        long id = strtol(p, &end, 10);
        if (end == p || id < 1 || id > 9999 || count == TOUR_LIST_MAX) return false;
        ids[count] = (int) id;
        from[count] = to[count] = 0;
        p = end;
        if (*p == ':') {
            long first = strtol(p + 1, &end, 10);
            if (end == p + 1 || *end != '-') return false;
            p = end + 1;
            long last = strtol(p, &end, 10);
            if (end == p || first < 200 || last <= first || last > TOUR_WINDOW_MAX) return false;
            from[count] = (int) first;
            to[count] = (int) last;
            p = end;
        }
        sectionsNeeded += to[count] > 0 ? 2 : 1;
        count++;
        if (*p == ',') p++;
        else if (*p != '\0') return false;
    }
    if (count == 0) return false;
    /* What follows the last window (the win and the way out) is a section of its own. */
    if (to[count - 1] > 0) sectionsNeeded++;
    if (sectionsNeeded > OF_BENCH_MAX_SECTIONS) return false;
    size_t used = (size_t) snprintf(g_listScript, sizeof(g_listScript), "%s", prefix);
    int nj = 0, ns = 0, base = TOUR_FIRST_VISIT;
    g_listSections[ns++] = (OfBenchSection) { "boot to the first room", TOUR_FIRST_VISIT, "boot", NULL, NULL, NULL };
    for (int v = 0; v < count; v++) {
        snprintf(g_listSets[v], sizeof(g_listSets[v]), "battlegroup=%d,border=0,mercy=0,hp=99,maxhp=99,encounter=0", ids[v]);
        snprintf(g_listNames[v], sizeof(g_listNames[v]), "battlegroup %d", ids[v]);
        snprintf(g_listTags[v], sizeof(g_listTags[v]), "b%d", ids[v]);
        if (nj + 6 > TOUR_LIST_JUMPS) return false; /* room for a plain visit's six, or a window's first two */
        g_listJumps[nj++] = (OfJump) { base, 12, "encounter=0", NULL }; /* the Ruins room */
        g_listJumps[nj++] = (OfJump) { base + 100, -1, g_listSets[v], "obj_battleblcon" };
        if (to[v] == 0) {
            for (size_t k = 0; k < sizeof(visit) / sizeof(visit[0]); k++) {
                used += (size_t) snprintf(g_listScript + used, sizeof(g_listScript) - used, ",%d:%s", base + visit[k].at, visit[k].key);
                if (used >= sizeof(g_listScript)) return false;
            }
            g_listJumps[nj++] = (OfJump) { base + 250, -1, "hp=99", NULL };
            g_listJumps[nj++] = (OfJump) { base + 350, -1, "hp=99", NULL };
            g_listJumps[nj++] = (OfJump) { base + 450, -1, "hp=99", NULL };
            g_listJumps[nj++] = (OfJump) { base + 500, -1, "monster[0]=0,monster[1]=0,monster[2]=0,hp=99", NULL }; /* won */
            g_listSections[ns++] = (OfBenchSection) { g_listNames[v], base + TOUR_VISIT - 1, g_listTags[v], NULL, NULL, NULL };
            base += TOUR_VISIT;
            continue;
        }
        used += (size_t) snprintf(g_listScript + used, sizeof(g_listScript) - used, ",%d:L*20,%d:R*20", base + 30, base + 60);
        for (int at = 160, k = 0; at < to[v]; at += 40, k++) {
            used += (size_t) snprintf(g_listScript + used, sizeof(g_listScript) - used, ",%d:Z,%d:%s", base + at, base + at + 8, moves[k % 4]);
            if (used >= sizeof(g_listScript) - 64) return false;
        }
        used += (size_t) snprintf(g_listScript + used, sizeof(g_listScript) - used, ",%d:Z,%d:Z,%d:Z", base + to[v] + 30, base + to[v] + 45, base + to[v] + 60);
        for (int at = 250; at < to[v]; at += 50) {
            if (nj >= TOUR_LIST_JUMPS - 2) return false;
            g_listJumps[nj++] = (OfJump) { base + at, -1, "hp=99", NULL };
        }
        g_listJumps[nj++] = (OfJump) { base + to[v], -1, "monster[0]=0,monster[1]=0,monster[2]=0,hp=99", NULL }; /* won */
        snprintf(g_listSetupNames[v], sizeof(g_listSetupNames[v]), "before %d's window", ids[v]);
        snprintf(g_listSetupTags[v], sizeof(g_listSetupTags[v]), "s%d", ids[v]);
        g_listSections[ns++] = (OfBenchSection) { g_listSetupNames[v], base + from[v] - 1, g_listSetupTags[v], NULL, NULL, NULL };
        g_listSections[ns++] = (OfBenchSection) { g_listNames[v], base + to[v] - 1, g_listTags[v], "room_battle", NULL, NULL };
        base += to[v] + 100;
    }
    if (to[count - 1] > 0)
        g_listSections[ns++] = (OfBenchSection) { "after the last window", base - 1, "tail", NULL, NULL, NULL };
    *script = g_listScript;
    *jumps = g_listJumps;
    *jumpCount = nj;
    *sections = g_listSections;
    *sectionCount = ns;
    return true;
}

const OfGame ofGame = {
    .title = "Undertale",
    .dataFiles = "data.win, textures.bin and music.bin",
    .loadingFill = 0x7FE0,  /* the HP bar's yellow */
    .installPrompts = installPrompts,
    .natives = g_natives,
    .nativeCount = sizeof(g_natives) / sizeof(g_natives[0]),
#ifndef ENABLE_VM_TRACING
    .nativeScripts = g_nativeScripts,
    .nativeScriptCount = sizeof(g_nativeScripts) / sizeof(g_nativeScripts[0]),
#endif
    .nativesForgetVm = forgetNativeVm,
    .installCollisionFilter = installVineCollisionFilter,
    .battleUiInstall = battleUiInstall,
    .battleUiActive = battleUiActive,
    .speedFullResBattles = true,
    .speedHalfBattle = speedHalfBattle,
    .tallBattle = tallBattle,
    .tallBattleMaskBottom = false,
    .battlePrefetch = battlePrefetch,
    .strings = g_strings,
    .stringCount = sizeof(g_strings) / sizeof(g_strings[0]),
    .patchCode = patchInstructions,
    .benchTitle = "Undertale",
    .benchScript = g_script,
    .benchSections = g_sections,
    .benchSectionCount = (int) (sizeof(g_sections) / sizeof(g_sections[0])),
    .tourTitle = "Undertale battle tour",
    .tourScript = g_tourScript,
    .tourJumps = g_tourJumps,
    .tourJumpCount = (int) (sizeof(g_tourJumps) / sizeof(g_tourJumps[0])),
    .tourSections = g_tourSections,
    .tourSectionCount = (int) (sizeof(g_tourSections) / sizeof(g_tourSections[0])),
    .tourForList = tourForList,
    .bulletTitle = "Undertale bullet-hell tour",
    .bulletScript = g_bulletScript,
    .bulletJumps = g_bulletJumps,
    .bulletJumpCount = (int) (sizeof(g_bulletJumps) / sizeof(g_bulletJumps[0])),
    .bulletSections = g_bulletSections,
    .bulletSectionCount = (int) (sizeof(g_bulletSections) / sizeof(g_bulletSections[0])),
    .saberTitle = "Undertale Chaos Saber",
    .saberScript = g_saberScript,
    .saberJumps = g_saberJumps,
    .saberJumpCount = (int) (sizeof(g_saberJumps) / sizeof(g_saberJumps[0])),
    .saberSections = g_saberSections,
    .saberSectionCount = (int) (sizeof(g_saberSections) / sizeof(g_saberSections[0])),
    .floweyTitle = "Undertale Photoshop Flowey",
    .floweyScript = g_floweyScript,
    .floweyJumps = g_floweyJumps,
    .floweyJumpCount = (int) (sizeof(g_floweyJumps) / sizeof(g_floweyJumps[0])),
    .floweySections = g_floweySections,
    .floweySectionCount = (int) (sizeof(g_floweySections) / sizeof(g_floweySections[0])),
    .floweyOpening = g_floweyOpening,
    .floweyOpeningCount = (int) (sizeof(g_floweyOpening) / sizeof(g_floweyOpening[0])),
    .roomTitle = "Undertale room 57 snow patch",
    .roomScript = g_snowScript,
    .roomJumps = g_snowJumps,
    .roomJumpCount = (int) (sizeof(g_snowJumps) / sizeof(g_snowJumps[0])),
    .roomSections = g_snowSections,
    .roomSectionCount = (int) (sizeof(g_snowSections) / sizeof(g_snowSections[0])),
    .townTitle = "Undertale room 68 Snowdin Town",
    .townScript = g_townScript,
    .townJumps = g_townJumps,
    .townJumpCount = (int) (sizeof(g_townJumps) / sizeof(g_townJumps[0])),
    .townSections = g_townSections,
    .townSectionCount = (int) (sizeof(g_townSections) / sizeof(g_townSections[0])),
    .bridgeTitle = "Undertale room 67 bridge into Snowdin Town",
    .bridgeScript = g_bridgeScript,
    .bridgeJumps = g_bridgeJumps,
    .bridgeJumpCount = (int) (sizeof(g_bridgeJumps) / sizeof(g_bridgeJumps[0])),
    .bridgeSections = g_bridgeSections,
    .bridgeSectionCount = (int) (sizeof(g_bridgeSections) / sizeof(g_bridgeSections[0])),
    .hotlandTitle = "Undertale Hotland rooms 148 and 144, Waterfall room 97",
    .hotlandScript = g_hotlandScript,
    .hotlandJumps = g_hotlandJumps,
    .hotlandJumpCount = (int) (sizeof(g_hotlandJumps) / sizeof(g_hotlandJumps[0])),
    .hotlandSections = g_hotlandSections,
    .hotlandSectionCount = (int) (sizeof(g_hotlandSections) / sizeof(g_hotlandSections[0])),
    .ioDivisor = 1u,
    .ioAsyncBase = 110u,
    .ioAsyncStep = 2u,
    .savestateReason = savestateReason,
};
