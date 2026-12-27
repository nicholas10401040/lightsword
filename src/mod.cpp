// Light Sword Toggle: use the Light Sword outside the Palace of Twilight,
// with an R + X Sol switch and a Sol capacity meter.
#include <cstdio>
#include <cstring>

#include "mods/service.hpp"
#include "mods/svc/config.h"
#include "mods/svc/hook.hpp"
#include "mods/svc/item.h"
#include "mods/svc/log.h"
#include "mods/svc/message.h"
#include "mods/svc/ui.h"

#include "JSystem/J2DGraph/J2DGrafContext.h"
#include "JSystem/J2DGraph/J2DPicture.h"
#include "Z2AudioLib/Z2AudioMgr.h"
#include "Z2AudioLib/Z2SceneMgr.h"
#include "Z2AudioLib/Z2SeMgr.h"
#include "JSystem/J2DGraph/J2DScreen.h"
#include "JSystem/J3DGraphAnimator/J3DModel.h"
#include "JSystem/JKernel/JKRExpHeap.h"
#include "JSystem/JKernel/JKRHeap.h"
#include "JSystem/JKernel/JKRSolidHeap.h"
#include "JSystem/JParticle/JPAEmitter.h"
#include "JSystem/JParticle/JPAEmitterManager.h"
#include "JSystem/JParticle/JPAResourceManager.h"
#include "d/actor/d_a_alink.h"
#include "d/actor/d_a_arrow.h"
#include "d/actor/d_a_b_gnd.h"
#include "d/actor/d_a_obj_master_sword.h"
#include "d/d_cc_d.h"
#include "d/d_cc_uty.h"
#include "d/d_com_inf_game.h"
#include "d/d_item.h"
#include "d/d_kankyo.h"
#include "d/d_menu_collect.h"
#include "d/d_meter2_draw.h"
#include "d/d_meter2_info.h"
#include "d/d_pane_class.h"
#include "d/d_particle.h"
#include "d/d_stage.h"
#include "f_op/f_op_actor_mng.h"
#include "f_pc/f_pc_pause.h"
#include "m_Do/m_Do_audio.h"
#include "m_Do/m_Do_dvd_thread.h"
#include "m_Do/m_Do_ext.h"
#include "m_Do/m_Do_graphic.h"

DEFINE_MOD();
IMPORT_SERVICE(LogService, svc_log);
IMPORT_SERVICE(HookService, svc_hook);
IMPORT_SERVICE(ConfigService, svc_config);
IMPORT_SERVICE(UiService, svc_ui);
IMPORT_SERVICE(MessageService, svc_message);
IMPORT_SERVICE(ItemService, svc_item);

DEFINE_HOOK(&daAlink_c::checkLightSwordMtrl, CheckLightSwordMtrl);
DEFINE_HOOK(cc_at_check, CcAtCheck);
DEFINE_HOOK(&daAlink_c::handleWolfHowl, HandleWolfHowl);
DEFINE_HOOK(&daAlink_c::checkUpperItemActionBow, UpperActionBow);
DEFINE_HOOK(&daArrow_c::arrowShooting, ArrowShooting);
DEFINE_HOOK(&daAlink_c::draw, AlinkDraw);
DEFINE_HOOK(&daAlink_c::commonBottleDrink, BottleDrink);
DEFINE_HOOK(&daAlink_c::setBottleModel, BottleModel);
DEFINE_HOOK(&daPy_py_c::checkMasterSwordEquip, MasterSwordCheck);
DEFINE_HOOK(item_func_BOW, GetBow);
DEFINE_HOOK(item_func_WOOD_SHIELD, GetWallShield);
DEFINE_HOOK(&dMeter2Info_c::readItemTexture, ItemIcon);
DEFINE_HOOK(&dMenu_Collect2D_c::cursorPosSet, CollectCursor);
DEFINE_HOOK(&dMenu_Collect2D_c::setItemNameString, CollectName);
DEFINE_HOOK(&daItemBase_c::DrawBase, ItemDraw);
DEFINE_HOOK(mDoExt_modelUpdateDL, ModelDraw);
DEFINE_HOOK(dComIfGs_setCollectSword, CollectSword);
DEFINE_HOOK(&dMeter2Draw_c::drawKanteraScreen, DrawKanteraScreen);

namespace {

bool early_sword_name();

// Full meter, in enemy health points (about 30 normal Master Sword slashes).
constexpr int kSolMax = 600;
constexpr int kArrowCost = kSolMax / 5;  // 5 light arrows from a full meter
constexpr int kArrowDamage = 200;        // same as a Light Sword hit

ConfigVarHandle g_enabledVar = 0;
ConfigVarHandle g_damageVar = 0;
ConfigVarHandle g_earlyVar = 0;
ConfigVarHandle g_buttonVar = 0;
ConfigVarHandle g_meterVar = 0;
ConfigVarHandle g_unlimitedVar = 0;
ConfigVarHandle g_bowLockVar = 0;
ConfigVarHandle g_potionVar = 0;
ConfigVarHandle g_earlySwordVar = 0;
ConfigVarHandle g_earlyBowVar = 0;
ConfigVarHandle g_earlyShieldVar = 0;
ConfigVarHandle g_beatenVar = 0;  // not shown: set when Ganondorf falls

bool g_solOn = false;      // Sol switched on
int g_solCharge = kSolMax;
bool g_forced = false;     // glow is on because of this mod
dCcD_GObjInf* g_masked = nullptr;
int g_healthBefore = 0;
bool g_swordHit = false;
float g_meterX = 0.0f;
float g_meterY = 40.0f;
bool g_solBow = false;   // decided each time the bow is drawn
bool g_arrowHit = false;
const void* g_solArrows[6] = {};  // colliders of light arrows in flight
int g_nextArrow = 0;

bool get_bool(ConfigVarHandle var) {
    bool value = false;
    return svc_config->get_bool(mod_ctx, var, &value) == MOD_OK && value;
}

// A meter that actually drains.
bool limited() {
    return get_bool(g_meterVar) && !get_bool(g_unlimitedVar);
}

bool bow_allowed() {
    return !get_bool(g_bowLockVar) || get_bool(g_beatenVar);
}

// The Ordon sword standing in for the Master Sword. The save is not told.
bool early_sword() {
    return get_bool(g_earlySwordVar) && dComIfGs_getSelectEquipSword() == dItemNo_SWORD_e &&
           !dComIfGs_isCollectSword(COLLECT_MASTER_SWORD);
}

// The Master Sword in hand, real or stood in for by the Ordon sword.
bool master_in_hand(daAlink_c* link) {
    return early_sword() || link->checkMasterSwordEquip();
}

// The Master Sword can carry Sol: it is owned, and the options allow it.
bool sword_path() {
    if (get_bool(g_earlySwordVar) && !dComIfGs_isCollectSword(COLLECT_MASTER_SWORD)) {
        return early_sword() || dComIfGs_isCollectSword(COLLECT_ORDON_SWORD);
    }
    if (!dComIfGs_isCollectSword(COLLECT_MASTER_SWORD)) {
        return false;
    }
    if (dComIfGs_isCollectSword(COLLECT_LIGHT_SWORD)) {
        return get_bool(g_enabledVar);
    }
    // Early activation stays off inside the Palace of Twilight (D_MN08).
    return get_bool(g_earlyVar) &&
           std::strncmp(dComIfGp_getStartStageName(), "D_MN08", 6) != 0;
}

bool bow_path() {
    return bow_allowed() && dComIfGs_getItem(SLOT_4, false) == dItemNo_BOW_e;
}

// The meter and R + X work for human Link once either weapon can use Sol.
bool sol_available(daAlink_c* link) {
    return !link->checkWolf() && (sword_path() || bow_path());
}

// Only the Master Sword takes Sol itself.
bool sol_usable(daAlink_c* link) {
    if (link->checkWolf() || !sword_path() || !master_in_hand(link)) {
        return false;
    }
    return !dComIfGs_isCollectSword(COLLECT_LIGHT_SWORD) ||
           daPy_py_c::checkLightMasterSwordEquip();
}

// With the meter, Sol stays on until it is empty. Without it, R + X flips it.
bool sol_on() {
    if (limited()) {
        return g_solOn && g_solCharge > 0;
    }
    return !get_bool(g_buttonVar) || g_solOn;
}

// Whether the bow comes out as the light bow.
bool sol_ready(daAlink_c* link) {
    return sol_available(link) && bow_allowed() && sol_on();
}

// Zelda's bow and light arrow, loaded from the final battle's archive.
constexpr int kArrowModels = 8;
request_of_phase_process_class g_zeldaPhase = {};
JKRSolidHeap* g_zeldaHeap = nullptr;
J3DModel* g_zeldaBow = nullptr;
J3DModel* g_lightArrows[kArrowModels] = {};
int g_nextModel = 0;
bool g_zeldaTried = false;
J3DModel* g_linkBow = nullptr;  // Link's own bow while ours is being drawn

// Zelda's bow animations: 0xB bends the string back, 0xC lets it go.
mDoExt_bckAnm g_drawAnm;
mDoExt_bckAnm g_releaseAnm;
bool g_stringAnm = false;
bool g_stringPulled = false;
float g_stringFrame = 1000.0f;

bool init_bow_anm(mDoExt_bckAnm& anm, int resource) {
    J3DAnmTransform* bck = static_cast<J3DAnmTransform*>(dComIfG_getObjectRes("HoZelda", resource));
    return bck != nullptr && anm.init(bck, 1, 0, 1.0f, 0, -1, false);
}

// The string is pulled while an arrow is nocked, and springs back after the shot.
void pose_zelda_bow(daAlink_c* link) {
    if (!g_stringAnm) {
        return;
    }
    const bool pulled = link->mItemAcKeep.getActor() != nullptr;
    if (pulled != g_stringPulled) {
        g_stringPulled = pulled;
        g_stringFrame = 0.0f;
    }
    mDoExt_bckAnm& anm = pulled ? g_drawAnm : g_releaseAnm;
    const float last = anm.getBckAnm()->getFrameMax() - 0.001f;
    g_stringFrame = g_stringFrame + 1.0f < last ? g_stringFrame + 1.0f : last;
    anm.entry(g_zeldaBow->getModelData(), g_stringFrame);
}

J3DModel* make_model(int resource) {
    J3DModelData* data = static_cast<J3DModelData*>(dComIfG_getObjectRes("HoZelda", resource));
    return data != nullptr ? mDoExt_J3DModel__create(data, 0x80000, 0x11000084) : nullptr;
}

void load_zelda_models() {
    if (g_zeldaTried || dComIfG_resLoad(&g_zeldaPhase, "HoZelda") != cPhs_COMPLEATE_e) {
        return;
    }
    g_zeldaTried = true;
    g_zeldaHeap = mDoExt_createSolidHeapFromGameToCurrent(0x40000, 0x20);
    if (g_zeldaHeap != nullptr) {
        g_zeldaBow = make_model(0x20);
        for (J3DModel*& model : g_lightArrows) {
            model = make_model(0x1f);
        }
        g_stringAnm = init_bow_anm(g_drawAnm, 0xB) && init_bow_anm(g_releaseAnm, 0xC);
        mDoExt_restoreCurrentHeap();
        mDoExt_adjustSolidHeap(g_zeldaHeap);
    }
    char line[96];
    std::snprintf(line, sizeof(line), "SOLLOOK heap=%d bow=%d arrow=%d string=%d",
        static_cast<int>(g_zeldaHeap != nullptr), static_cast<int>(g_zeldaBow != nullptr),
        static_cast<int>(g_lightArrows[0] != nullptr), static_cast<int>(g_stringAnm));
    svc_log->info(mod_ctx, line);
}

void use_light_arrow_model(daArrow_c* arrow) {
    for (J3DModel* model : g_lightArrows) {
        if (model == nullptr || arrow->mpModel == model) {
            return;
        }
    }
    arrow->mpModel = g_lightArrows[g_nextModel];
    g_nextModel = (g_nextModel + 1) % kArrowModels;
}

// Show Zelda's bow in place of Link's only while he is being drawn, so the game's
// own bow animation keeps working on Link's model.
HookAction on_link_draw_pre(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    g_linkBow = nullptr;
    const bool bowOut = link->mEquipItem == dItemNo_BOW_e ||
                        link->mEquipItem == dItemNo_BOMB_ARROW_e;
    if (g_solBow && bowOut && g_zeldaBow != nullptr && link->mHeldItemModel != nullptr) {
        g_zeldaBow->setBaseTRMtx(link->mHeldItemModel->getBaseTRMtx());
        pose_zelda_bow(link);
        g_zeldaBow->calc();
        g_env_light.setLightTevColorType_MAJI(g_zeldaBow, &link->tevStr);
        g_linkBow = link->mHeldItemModel;
        link->mHeldItemModel = g_zeldaBow;
    }
    return HOOK_CONTINUE;
}

void on_link_draw_post(ModContext*, void* args, void*, void*) {
    if (g_linkBow != nullptr) {
        mods::arg<daAlink_c*>(args, 0)->mHeldItemModel = g_linkBow;
        g_linkBow = nullptr;
    }
}

// Light arrow effects. They live in the final battle's particle file, which the game
// only loads there, so load it ourselves into a third effect slot.
constexpr u8 kOurSlot = 2;
constexpr u16 kHitEffects[] = {0x896F, 0x8970, 0x8971, 0x8972, 0x8973, 0x8974};
constexpr u16 kChargeEffects[] = {0x8975, 0x8976, 0x8977, 0x8978};

JPAResourceManager* g_fxRes = nullptr;
mDoDvdThd_toMainRam_c* g_fxLoad = nullptr;
int g_fxFile = 0;  // next particle file to look in; 256 = finished
JPAResourceManager* g_resSlots[3] = {};
JPAResourceManager** g_gameSlots = nullptr;

struct HitEmitter {
    JPABaseEmitter* emitter;
    int timeLeft;
};
HitEmitter g_hitEmitters[36] = {};
int g_nextHitEmitter = 0;
JPABaseEmitter* g_chargeEmitters[4] = {};

struct FlyingArrow {
    bool active;
    fpc_ProcID id;
    const void* collider;
    cXyz last;
    csXyz angle;
    int age;
};
FlyingArrow g_flying[6] = {};
int g_nextFlying = 0;

// Looks through the game's particle files, one at a time, for the light arrow effects.
void load_arrow_effects() {
    // Prefer a file that has both the arrow and the shock effects.
    static int arrowOnly = -1;
    static bool settle = false;
    if (g_fxRes != nullptr) {
        return;
    }
    if (g_fxFile > 255) {
        if (arrowOnly < 0 || settle) {
            return;
        }
        settle = true;
        g_fxFile = arrowOnly;
    }
    if (g_fxLoad == nullptr) {
        char path[40];
        std::snprintf(path, sizeof(path), "/res/Particle/Pscene%03d.jpc", g_fxFile);
        g_fxLoad = mDoDvdThd_toMainRam_c::create(path, 0, mDoExt_getArchiveHeap());
        if (g_fxLoad == nullptr) {
            ++g_fxFile;
        }
        return;
    }
    if (!g_fxLoad->sync()) {
        return;
    }
    void* data = g_fxLoad->getMemAddress();
    JKR_DELETE(g_fxLoad);
    g_fxLoad = nullptr;
    const int file = g_fxFile++;
    if (data == nullptr) {
        return;
    }

    JKRSolidHeap* heap = mDoExt_createSolidHeapFromGameToCurrent(0x100000, 0x20);
    if (heap == nullptr) {
        JKRFree(data);
        return;
    }
    JPAResourceManager* res = JKR_NEW_ARGS (heap, 0) JPAResourceManager(data, heap);
    mDoExt_restoreCurrentHeap();
    const bool arrow = res != nullptr && res->checkUserIndexDuplication(kHitEffects[0]);
    const bool shock = arrow && res->checkUserIndexDuplication(0x8B95);
    if (arrow && !shock && arrowOnly < 0) {
        arrowOnly = file;
    }
    if (arrow && (shock || settle)) {
        res->swapTexture(mDoGph_gInf_c::getFrameBufferTimg(), "dummy");
        mDoExt_adjustSolidHeap(heap);
        g_fxRes = res;
        char line[64];
        std::snprintf(line, sizeof(line), "SOLFX effects file %d shock=%d", file,
            static_cast<int>(shock));
        svc_log->info(mod_ctx, line);
    } else {
        mDoExt_destroySolidHeap(heap);
        JKRFree(data);
    }
}

bool use_our_slot() {
    JPAEmitterManager* manager = dPa_control_c::getEmitterManager();
    if (g_fxRes == nullptr || manager == nullptr) {
        return false;
    }
    if (manager->pResMgrAry != g_resSlots) {
        g_gameSlots = manager->pResMgrAry;
        g_resSlots[0] = g_gameSlots[0];
        g_resSlots[1] = g_gameSlots[1];
        g_resSlots[2] = g_fxRes;
        manager->pResMgrAry = g_resSlots;
        manager->ridMax = 3;
    }
    return true;
}

// Same drawing group the game would choose for this effect.
u8 effect_group(u32 work) {
    u8 group = 0;
    if (work & 1) group = 0;
    else if (work & 2) group = 1;
    else if (work & 4) group = 2;
    else if (work & 8) group = 3;
    else if (work & 0x4000) group = 4;
    else if (work & 0x8000) group = 5;
    if (work & 0x10) {
        if (group <= 3) group = group + 8;
        else if (group == 4) group = 6;
        else if (group == 5) group = 7;
    }
    if (work & 0x80) group = 13;
    else if (work & 0x1000) group = 12;
    else if (work & 0x2000) group = 14;
    return group;
}

JPABaseEmitter* start_effect(u16 id, const cXyz& pos) {
    if (!use_our_slot() || !g_fxRes->checkUserIndexDuplication(id)) {
        return nullptr;
    }
    JGeometry::TVec3<f32> at(pos.x, pos.y, pos.z);
    return dPa_control_c::getEmitterManager()->createSimpleEmitterID(
        at, id, effect_group(g_fxRes->getResUserWork(id)), kOurSlot, nullptr, nullptr);
}

// Zelda's arrow sounds are in the final battle's sound banks, so load those too.
void load_arrow_sounds() {
    // The audio manager is the scene manager; Z2GetSceneMgr() is empty inside a mod.
    Z2AudioMgr* audio = Z2AudioMgr::getInterface();
    if (audio != nullptr) {
        Z2SceneMgr* scene = static_cast<Z2SceneMgr*>(audio);
        const bool first = scene->loadSeWave(0x8C);
        const bool second = scene->loadSeWave(0x63);
        char line[64];
        std::snprintf(line, sizeof(line), "SOLSND load %d %d",
            static_cast<int>(first), static_cast<int>(second));
        svc_log->info(mod_ctx, line);
    }
}

void play_sound(u32 id, const cXyz& pos, s8 reverb) {
    // The sound keeps reading its position after this returns, so keep it alive.
    static cXyz positions[8];
    static int next = 0;
    positions[next] = pos;
    mDoAud_seStart(id, &positions[next], 0, reverb);
    next = (next + 1) % 8;
}

// Ganondorf's electric shock, on whatever a light arrow hits.
constexpr u16 kShockEffects[] = {0x8B95, 0x8B96, 0x8B97};
constexpr int kShockFrames = 75;

struct Shock {
    int timeLeft;
    fpc_ProcID id;
    bool stunned;
    cXyz pos;
    JPABaseEmitter* emitters[3];
};
Shock g_shocks[4] = {};

void end_shock(Shock& shock) {
    if (shock.stunned) {
        fopAc_ac_c* enemy = fopAcM_SearchByID(shock.id);
        if (enemy != nullptr) {
            fpcPause_Disable(enemy, 1);
        }
        shock.stunned = false;
    }
    for (JPABaseEmitter*& emitter : shock.emitters) {
        if (emitter != nullptr && emitter->mResMgrID == kOurSlot) {
            emitter->quitImmortalEmitter();
            emitter->becomeInvalidEmitter();
        }
        emitter = nullptr;
    }
    shock.timeLeft = 0;
}

cXyz body_center(fopAc_ac_c* actor) {
    cXyz center;
    center.x = (actor->current.pos.x + actor->eyePos.x) * 0.5f;
    center.y = (actor->current.pos.y + actor->eyePos.y) * 0.5f;
    center.z = (actor->current.pos.z + actor->eyePos.z) * 0.5f;
    return center;
}

// Electricity plus a short stun. A deadly hit dies when the stun ends.
void start_shock(fopAc_ac_c* enemy) {
    if (fopAcM_GetGroup(enemy) != fopAc_ENEMY_e) {
        return;
    }
    const fpc_ProcID id = fopAcM_GetID(enemy);
    Shock* slot = &g_shocks[0];
    for (Shock& shock : g_shocks) {
        if (shock.timeLeft > 0 && shock.id == id) {
            shock.timeLeft = kShockFrames;
            return;
        }
        if (shock.timeLeft < slot->timeLeft) {
            slot = &shock;
        }
    }
    end_shock(*slot);

    // Boss and mini-boss rooms (names like D_MN05A) are never frozen.
    const char* stage = dComIfGp_getStartStageName();
    const bool bossRoom = std::strncmp(stage, "D_MN", 4) == 0 && std::strlen(stage) > 6;

    slot->timeLeft = kShockFrames;
    slot->id = id;
    slot->pos = body_center(enemy);
    slot->stunned = !bossRoom;
    if (slot->stunned) {
        fpcPause_Enable(enemy, 1);
    }
}

void update_shocks(daAlink_c* link) {
    const s8 reverb = dComIfGp_getReverb(fopAcM_GetRoomNo(link));
    for (Shock& shock : g_shocks) {
        if (shock.timeLeft <= 0) {
            continue;
        }
        if (--shock.timeLeft == 0) {
            end_shock(shock);
            continue;
        }
        fopAc_ac_c* enemy = fopAcM_SearchByID(shock.id);
        if (enemy != nullptr) {
            shock.pos = body_center(enemy);
        }
        for (int i = 0; i < 3; i++) {
            if (shock.emitters[i] == nullptr) {
                shock.emitters[i] = start_effect(kShockEffects[i], shock.pos);
                if (shock.emitters[i] != nullptr) {
                    shock.emitters[i]->becomeImmortalEmitter();
                }
            } else {
                shock.emitters[i]->setGlobalTranslation(shock.pos.x, shock.pos.y, shock.pos.z);
            }
        }
        mDoAud_seStartLevel(Z2SE_EN_GND_DENKIBIRI, &shock.pos, 0, reverb);
    }
}

// The sun burst where a light arrow lands.
void light_burst(const cXyz& pos, const csXyz& angle) {
    daAlink_c* link = static_cast<daAlink_c*>(dComIfGp_getPlayer(0));
    if (link != nullptr) {
        play_sound(Z2SE_ZELDA_ARROW_HIT, pos, dComIfGp_getReverb(fopAcM_GetRoomNo(link)));
    }
    for (u16 id : kHitEffects) {
        JPABaseEmitter* emitter = start_effect(id, pos);
        if (emitter == nullptr) {
            continue;
        }
        JGeometry::TVec3<s16> rotation(angle.x, angle.y, angle.z);
        emitter->setGlobalRotation(rotation);
        g_hitEmitters[g_nextHitEmitter] = {emitter, 60};
        g_nextHitEmitter = (g_nextHitEmitter + 1) % 36;
    }
}

void stop_charge_effects() {
    for (JPABaseEmitter*& emitter : g_chargeEmitters) {
        if (emitter != nullptr && emitter->mResMgrID == kOurSlot) {
            emitter->quitImmortalEmitter();
            emitter->becomeInvalidEmitter();
        }
        emitter = nullptr;
    }
}

// The glow on the tip of a light arrow, nocked or flying.
void charge_glow(daArrow_c* arrow) {
    if (arrow->mpModel == nullptr) {
        return;
    }
    const Vec tip = {0.0f, 0.0f, 90.0f};
    cXyz pos;
    mDoMtx_multVec(arrow->mpModel->getBaseTRMtx(), &tip, &pos);
    for (int i = 0; i < 4; i++) {
        if (g_chargeEmitters[i] == nullptr) {
            g_chargeEmitters[i] = start_effect(kChargeEffects[i], pos);
            if (g_chargeEmitters[i] != nullptr) {
                g_chargeEmitters[i]->becomeImmortalEmitter();
            }
        } else {
            g_chargeEmitters[i]->setGlobalTranslation(pos.x, pos.y, pos.z);
        }
    }
}

// Light carried by a light arrow, nocked or flying, until it lands.
LIGHT_INFLUENCE g_arrowLight = {};
bool g_arrowLit = false;

void set_arrow_light(daArrow_c* arrow) {
    if (arrow == nullptr) {
        if (g_arrowLit) {
            dKy_plight_cut(&g_arrowLight);
            g_arrowLit = false;
        }
        return;
    }
    g_arrowLight.mPosition = arrow->current.pos;
    g_arrowLight.mColor.r = 255;
    g_arrowLight.mColor.g = 220;
    g_arrowLight.mColor.b = 130;
    g_arrowLight.mPow = 600.0f;
    g_arrowLight.mFluctuation = 1.0f;
    if (!g_arrowLit) {
        dKy_plight_set(&g_arrowLight);
        g_arrowLit = true;
    }
}

// Runs every frame.
void update_arrow_effects(daAlink_c* link) {
    // A new area deletes every effect, so forget ours.
    static daAlink_c* lastLink = nullptr;
    static char lastStage[9] = {};
    const char* stage = dComIfGp_getStartStageName();
    if (link != lastLink || std::strncmp(stage, lastStage, 8) != 0) {
        lastLink = link;
        std::strncpy(lastStage, stage, 8);
        for (JPABaseEmitter*& emitter : g_chargeEmitters) emitter = nullptr;
        for (HitEmitter& hit : g_hitEmitters) hit = {};
        for (FlyingArrow& arrow : g_flying) arrow.active = false;
        for (Shock& shock : g_shocks) shock = {};
        g_arrowLit = false;  // a new area empties the light list too
        if (sol_available(link)) load_arrow_sounds();
    }

    static bool soundsLoaded = false;
    if (sol_available(link)) {
        load_arrow_effects();
        if (!soundsLoaded) {
            soundsLoaded = true;
            load_arrow_sounds();
        }
    }
    update_shocks(link);

    // Draw and hold sounds while a light arrow is nocked.
    static bool wasNocked = false;
    static cXyz bowPos;
    fopAc_ac_c* nocked = link->mItemAcKeep.getActor();
    const bool isNocked =
        g_solBow && nocked != nullptr && fopAcM_GetName(nocked) == fpcNm_ARROW_e;
    if (isNocked) {
        bowPos = link->current.pos;
        const s8 reverb = dComIfGp_getReverb(fopAcM_GetRoomNo(link));
        if (!wasNocked) {
            mDoAud_seStart(Z2SE_ZELDA_ARROW_DRAW, &bowPos, 0, reverb);
        }
        mDoAud_seStartLevel(Z2SE_ZELDA_ARROW_READY, &bowPos, 0, reverb);
    }
    wasNocked = isNocked;
    if (g_fxRes == nullptr) {
        return;
    }
    use_our_slot();

    for (HitEmitter& hit : g_hitEmitters) {
        if (hit.emitter != nullptr && --hit.timeLeft <= 0) {
            if (hit.emitter->mResMgrID == kOurSlot) {
                hit.emitter->becomeInvalidEmitter();
            }
            hit.emitter = nullptr;
        }
    }

    daArrow_c* glowing = nullptr;
    for (FlyingArrow& flying : g_flying) {
        if (!flying.active) {
            continue;
        }
        fopAc_ac_c* actor = fopAcM_SearchByID(flying.id);
        // Gone, or stopped against something: it has landed.
        if (actor == nullptr ||
            (++flying.age > 2 && actor->current.pos.abs(flying.last) < 40.0f))
        {
            light_burst(actor != nullptr ? actor->current.pos : flying.last, flying.angle);
            flying.active = false;
            continue;
        }
        flying.last = actor->current.pos;
        flying.angle = actor->shape_angle;
        glowing = static_cast<daArrow_c*>(actor);
    }

    fopAc_ac_c* held = link->mItemAcKeep.getActor();
    if (g_solBow && held != nullptr && fopAcM_GetName(held) == fpcNm_ARROW_e &&
        (!limited() || g_solCharge > 0))
    {
        glowing = static_cast<daArrow_c*>(held);
    }
    set_arrow_light(glowing);
    if (glowing != nullptr) {
        charge_glow(glowing);
    } else {
        stop_charge_effects();
    }
}

// An enemy was struck: burst at the exact point.
void burst_on_hit(dCcD_GObjInf* collider) {
    for (FlyingArrow& flying : g_flying) {
        if (flying.active && flying.collider == static_cast<const void*>(collider)) {
            light_burst(*collider->GetAtHitPosP(), flying.angle);
            flying.active = false;
        }
    }
}

// The light bow only fires light arrows. With the meter empty it acts like having
// no arrows: nothing gets nocked, so nothing fires until the bow is put away.
bool light_bow_empty() {
    return g_solBow && limited() && g_solCharge <= 0;
}

void unnock_if_empty(daAlink_c* link) {
    fopAc_ac_c* held = link->mItemAcKeep.getActor();
    if (light_bow_empty() && held != nullptr && fopAcM_GetName(held) == fpcNm_ARROW_e) {
        link->deleteArrow();
    }
}

// Runs every frame. When the bow is newly taken out, Sol on gives the light bow.
void track_bow(daAlink_c* link) {
    static bool bowWasOut = false;
    const bool bowOut = link->mEquipItem == dItemNo_BOW_e ||
                        link->mEquipItem == dItemNo_BOMB_ARROW_e;
    if (bowOut && !bowWasOut) {
        // The Ganondorf horseback fight keeps the game's own bow.
        g_solBow = sol_ready(link) && fopAcM_SearchByName(fpcNm_B_GND_e) == nullptr;
        char line[96];
        std::snprintf(line, sizeof(line), "SOLBOW drawn item=%d light=%d meter=%d",
            static_cast<int>(link->mEquipItem), static_cast<int>(g_solBow), g_solCharge);
        svc_log->info(mod_ctx, line);
    }
    if (!bowOut) {
        g_solBow = false;
    }
    bowWasOut = bowOut;
    unnock_if_empty(link);

    // While the light bow is out, the nocked arrow looks like a light arrow.
    if (g_solBow) {
        load_zelda_models();
        fopAc_ac_c* held = link->mItemAcKeep.getActor();
        if (held != nullptr && fopAcM_GetName(held) == fpcNm_ARROW_e &&
            (!limited() || g_solCharge > 0))
        {
            daArrow_c* arrow = static_cast<daArrow_c*>(held);
            if (arrow->mArrowType == 0) {
                use_light_arrow_model(arrow);
            }
        }
    }
}

void give_early_bow();
void give_early_shield();
void find_grove_sword();
void repair_master_flag();

void on_light_sword_check_post(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    g_forced = false;
    repair_master_flag();
    if (get_bool(g_unlimitedVar)) {
        g_solCharge = kSolMax;
    }
    // Remember the final blow on Ganondorf (22 = his defeat).
    b_gnd_class* ganon = static_cast<b_gnd_class*>(fopAcM_SearchByName(fpcNm_B_GND_e));
    if (ganon != nullptr && ganon->mActionMode == 22 && !get_bool(g_beatenVar)) {
        svc_config->set_bool(mod_ctx, g_beatenVar, true);
    }
    // With the R + X option off, a full meter switches Sol on by itself.
    if (get_bool(g_meterVar) && !get_bool(g_buttonVar) && g_solCharge >= kSolMax) {
        g_solOn = true;
    }
    give_early_bow();
    give_early_shield();
    find_grove_sword();
    track_bow(link);
    update_arrow_effects(link);

    // The game has already turned it on.
    if (link->checkNoResetFlg3(daPy_py_c::FLG3_UNK_100000) || !sol_usable(link)) {
        return;
    }
    if (!sol_on()) {
        return;
    }
    // Leave the Ganondorf horseback fight as it is.
    if (fopAcM_SearchByName(fpcNm_B_GND_e) != nullptr) {
        return;
    }

    link->onNoResetFlg3(daPy_py_c::FLG3_UNK_100000);
    g_forced = true;
}

// The game's own R + X shortcut (wolf howl) takes the X press before anything else
// sees it, so the Sol switch listens there. Wolf howling is left alone.
HookAction on_wolf_howl_pre(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    // Works with anything in hand. With the meter it only switches on, and only when full.
    if (!get_bool(g_buttonVar) || !sol_available(link)) {
        return HOOK_CONTINUE;
    }
    if (!limited()) {
        g_solOn = !g_solOn;
    } else if (!g_solOn && g_solCharge >= kSolMax) {
        g_solOn = true;
    }
    return HOOK_CONTINUE;
}

// The light bow cannot use bomb arrows: swap back to a plain arrow.
HookAction on_bow_action_pre(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    // Runs just before the game checks for the button release.
    unnock_if_empty(link);
    if (g_solBow && sol_available(link) && link->mEquipItem != dItemNo_PACHINKO_e &&
        (!limited() || g_solCharge > 0) && link->field_0x301e == 1)
    {
        link->field_0x301e = 0;
        if (link->mItemAcKeep.getActor() != nullptr) {
            link->deleteArrow();
            link->makeArrow();
        }
    }
    return HOOK_CONTINUE;
}

// A shot from the light bow becomes a light arrow and uses the meter.
void on_arrow_shot_post(ModContext*, void* args, void*, void*) {
    daArrow_c* arrow = mods::arg<daArrow_c*>(args, 0);
    const void* collider = static_cast<dCcD_GObjInf*>(&arrow->field_0x688);
    for (const void*& slot : g_solArrows) {
        if (slot == collider) {
            slot = nullptr;
        }
    }

    daAlink_c* link = static_cast<daAlink_c*>(dComIfGp_getPlayer(0));
    char line[96];
    std::snprintf(line, sizeof(line), "SOLBOW shot type=%d light=%d meter=%d",
        static_cast<int>(arrow->mArrowType), static_cast<int>(g_solBow), g_solCharge);
    svc_log->info(mod_ctx, line);

    if (!g_solBow || link == nullptr || arrow->mArrowType != 0 || !sol_available(link) ||
        fopAcM_SearchByName(fpcNm_B_GND_e) != nullptr)
    {
        return;
    }
    if (limited()) {
        if (g_solCharge <= 0) {
            return;
        }
        // Any charge left is enough for one last shot.
        g_solCharge -= kArrowCost;
        if (g_solCharge <= 0) {
            g_solCharge = 0;
            g_solOn = false;
        }
    }
    arrow->field_0x688.SetAtMtrl(dCcD_MTRL_LIGHT);
    use_light_arrow_model(arrow);
    play_sound(Z2SE_ZELDA_ARROW_SHOT, arrow->current.pos,
        dComIfGp_getReverb(fopAcM_GetRoomNo(link)));
    g_flying[g_nextFlying] = {true, fopAcM_GetID(arrow), collider, arrow->current.pos,
                              arrow->shape_angle, 0};
    g_nextFlying = (g_nextFlying + 1) % 6;
    g_solArrows[g_nextArrow] = collider;
    g_nextArrow = (g_nextArrow + 1) % 6;
}

// While a hit is being worked out, let the early sword read as the Master Sword in
// the save too. Parts of the game check that directly, which the check hook misses.
bool g_swordSwapped = false;

// dComIfGs_setSelectEquipSword also marks the sword as collected, so write the slot directly.
void set_equipped_sword_only(u8 item) {
    g_dComIfG_gameInfo.info.getPlayer().getPlayerStatusA().setSelectEquip(COLLECT_SWORD, item);
}

HookAction on_damage_pre(ModContext*, void* args, void*, void*) {
    if (early_sword()) {
        set_equipped_sword_only(dItemNo_MASTER_SWORD_e);
        g_swordSwapped = true;
    }
    fopAc_ac_c* enemy = mods::arg<fopAc_ac_c*>(args, 0);
    dCcU_AtInfo* info = mods::arg<dCcU_AtInfo*>(args, 1);
    g_masked = nullptr;
    g_swordHit = false;
    g_arrowHit = false;
    if (enemy == nullptr || info == nullptr || info->mpCollider == nullptr) {
        return HOOK_CONTINUE;
    }

    dCcD_GObjInf* collider = static_cast<dCcD_GObjInf*>(info->mpCollider);
    for (const void* slot : g_solArrows) {
        if (slot == static_cast<const void*>(collider)) {
            g_arrowHit = true;
            burst_on_hit(collider);
            g_healthBefore = enemy->health;
            return HOOK_CONTINUE;
        }
    }
    if (!collider->ChkAtType(AT_TYPE_NORMAL_SWORD)) {
        return HOOK_CONTINUE;
    }
    g_swordHit = true;
    g_healthBefore = enemy->health;

    // With bonus damage off, hits are worked out like normal Master Sword hits.
    if (g_forced && !get_bool(g_damageVar) && collider->GetAtMtrl() == dCcD_MTRL_LIGHT) {
        collider->SetAtMtrl(dCcD_MTRL_NONE);
        g_masked = collider;
    }
    return HOOK_CONTINUE;
}

void on_damage_post(ModContext*, void* args, void*, void*) {
    if (g_swordSwapped) {
        set_equipped_sword_only(dItemNo_SWORD_e);
        g_swordSwapped = false;
    }
    if (g_masked != nullptr) {
        g_masked->SetAtMtrl(dCcD_MTRL_LIGHT);
        g_masked = nullptr;
    }
    // Light arrows hit as hard as the Light Sword. Arrows never recharge the meter.
    if (g_arrowHit) {
        g_arrowHit = false;
        fopAc_ac_c* target = mods::arg<fopAc_ac_c*>(args, 0);
        if (fopAcM_GetName(target) != fpcNm_E_MM_MT_e) {
            int left = g_healthBefore - kArrowDamage;
            if (left < 0) {
                left = 0;
            }
            if (target->health > left) {
                target->health = left;
            }
            start_shock(target);
        }
        return;
    }
    if (!g_swordHit) {
        return;
    }
    g_swordHit = false;

    fopAc_ac_c* enemy = mods::arg<fopAc_ac_c*>(args, 0);
    daAlink_c* link = static_cast<daAlink_c*>(dComIfGp_getPlayer(0));
    // Any Master Sword hit fills the meter while Sol is off.
    if (!limited() || link == nullptr || !sol_available(link) ||
        !master_in_hand(link))
    {
        return;
    }

    // Temporary test: write each sword hit's numbers to the log.
    char line[128];
    std::snprintf(line, sizeof(line), "SOLHIT before=%d after=%d glow=%d meter=%d enemy=%d",
        g_healthBefore, static_cast<int>(enemy->health), static_cast<int>(g_forced),
        g_solCharge, static_cast<int>(fopAcM_GetName(enemy)));
    svc_log->info(mod_ctx, line);

    // Overkill does not count.
    int after = enemy->health > 0 ? enemy->health : 0;
    int removed = g_healthBefore - after;
    if (removed <= 0) {
        return;
    }
    // The Helmasaur's shell is its own object with 2000 placeholder health, so count
    // a hit on it as one normal slash. Everything else stays proportional.
    if (fopAcM_GetName(enemy) == fpcNm_E_MM_MT_e) {
        removed = 20;
    }

    if (g_forced) {
        g_solCharge -= removed;
        if (g_solCharge <= 0) {
            g_solCharge = 0;
            g_solOn = false;  // must refill completely before it can go on again
        }
    } else if (!g_solOn && !link->checkNoResetFlg3(daPy_py_c::FLG3_UNK_100000)) {
        g_solCharge += removed;
        if (g_solCharge > kSolMax) {
            g_solCharge = kSolMax;
        }
    }
}

// Magic potion: blue potion, blue jelly and purple jelly fill the Sol meter.
float g_lifeBefore = 0.0f;
bool g_purpleSwapped = false;

bool magic_item(int item) {
    return item == dItemNo_BLUE_BOTTLE_e || item == dItemNo_CHUCHU_BLUE_e ||
           item == dItemNo_CHUCHU_PURPLE_e;
}

bool magic_on(daAlink_c* link) {
    return link != nullptr && get_bool(g_potionVar) && get_bool(g_meterVar) && sol_available(link);
}

HookAction on_drink_pre(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    g_lifeBefore = dComIfGp_getItemLifeCount();
    // Purple jelly normally does something random. Drink it as a blue potion instead.
    g_purpleSwapped = link->mEquipItem == dItemNo_CHUCHU_PURPLE_e && magic_on(link);
    if (g_purpleSwapped) {
        link->mEquipItem = dItemNo_BLUE_BOTTLE_e;
    }
    return HOOK_CONTINUE;
}

void on_drink_post(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    const bool blue = link->mEquipItem == dItemNo_BLUE_BOTTLE_e ||
                      link->mEquipItem == dItemNo_CHUCHU_BLUE_e;
    const float added = dComIfGp_getItemLifeCount() - g_lifeBefore;
    if (blue && added > 0.0f && magic_on(link)) {
        dComIfGp_setItemLifeCount(-added, 0);
        g_solCharge = kSolMax;
    }
    // Only undo our own swap if the game has not put the bottle away meanwhile.
    if (g_purpleSwapped && link->mEquipItem == dItemNo_BLUE_BOTTLE_e) {
        link->mEquipItem = dItemNo_CHUCHU_PURPLE_e;
    }
    g_purpleSwapped = false;
}

// Magic potion is green in the bottle.
void on_bottle_model_post(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    if (magic_item(mods::arg<u16>(args, 1)) && magic_on(link) && link->field_0x0724 != nullptr) {
        link->field_0x0724->setFrame(1.0f);
    }
}

// New wording for the scoop message and the item screen.
bool magic_text(ModContext*, const MessageOverrideContext*, MessageTextData* out, void* data) {
    if (out == nullptr || !get_bool(g_potionVar) || !get_bool(g_meterVar)) {
        return false;
    }
    const char* text = static_cast<const char*>(data);
    out->text = reinterpret_cast<const uint8_t*>(text);
    out->text_size = std::strlen(text) + 1;
    return true;
}

void add_text(int id, MessageOverrideFn fn, const char* text) {
    MessageOverrideHandle handle = 0;
    svc_message->override_message_fn(mod_ctx, 0, id, MESSAGE_LANGUAGE_ENGLISH, fn,
        const_cast<char*>(text), &handle);
}

void register_magic_text() {
    for (const int item : {static_cast<int>(dItemNo_BLUE_BOTTLE_e),
             static_cast<int>(dItemNo_CHUCHU_BLUE_e), static_cast<int>(dItemNo_CHUCHU_PURPLE_e)})
    {
        const bool potion = item == dItemNo_BLUE_BOTTLE_e;
        add_text(item + 0x65, magic_text,
            potion ? "You got Magic Potion!\nDrink it to refill your\nSol meter."
                   : "You got Magic Jelly!\nDrink it to refill your\nSol meter.");
        add_text(item + 0x165, magic_text, potion ? "Magic Potion" : "Magic Jelly");
        add_text(item + 0x265, magic_text, "Drink it to refill your\nSol meter.");
    }
}

// The Ordon sword is called the Master Sword until the real one is earned.
bool early_sword_name() {
    return get_bool(g_earlySwordVar) && !dComIfGs_isCollectSword(COLLECT_MASTER_SWORD);
}

bool sword_text(ModContext*, const MessageOverrideContext*, MessageTextData* out, void* data) {
    if (out == nullptr || !early_sword_name()) {
        return false;
    }
    const char* text = static_cast<const char*>(data);
    out->text = reinterpret_cast<const uint8_t*>(text);
    out->text_size = std::strlen(text) + 1;
    return true;
}

void register_sword_text() {
    add_text(dItemNo_SWORD_e + 0x65, sword_text, "You got the Master Sword!");
}

// Master Sword icon wherever the game asks for the Ordon sword's.
HookAction on_item_icon_pre(ModContext*, void* args, void*, void*) {
    u8& item = mods::arg_ref<u8>(args, 1);
    if (item == dItemNo_SWORD_e && early_sword_name()) {
        item = dItemNo_MASTER_SWORD_e;
    }
    return HOOK_CONTINUE;
}

// Point the Ordon sword's slot at the game's own Master Sword name and description.
HookAction on_collect_name_pre(ModContext*, void* args, void*, void*) {
    dMenu_Collect2D_c* menu = mods::arg<dMenu_Collect2D_c*>(args, 0);
    // 0x18D is the Ordon sword's name, 0x18E the Master Sword's; descriptions are +0x100.
    if (early_sword_name() && menu->field_0x184[3][0] == 0x18D) {
        menu->field_0x184[3][0] = dItemNo_MASTER_SWORD_e + 0x165;
        menu->field_0x1d8[3][0] = dItemNo_MASTER_SWORD_e + 0x265;
    }
    return HOOK_CONTINUE;
}

// Draw the sword lying in Link's house as the sheathed Master Sword, using Link's own models.
HookAction on_item_draw_pre(ModContext*, void* args, void* retval, void*) {
    daItemBase_c* item = mods::arg<daItemBase_c*>(args, 0);
    if (fopAcM_GetProfName(item) != fpcNm_Obj_Sword_e || !early_sword_name()) {
        return HOOK_CONTINUE;
    }
    daAlink_c* link = static_cast<daAlink_c*>(daPy_getPlayerActorClass());
    if (link == nullptr || link->mpSwMModel == nullptr || link->mpSwMSheathModel == nullptr ||
        item->mpModel == nullptr)
    {
        return HOOK_CONTINUE;
    }

    // Lay the new model along the longest side of the one it replaces, flat side on its thinnest.
    J3DJoint* joint = item->mpModel->getModelData()->getJointNodePointer(0);
    const Vec lo = *joint->getMin();
    const Vec hi = *joint->getMax();
    const float size[3] = {hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    int longest = 0;
    int shortest = 0;
    for (int i = 1; i < 3; i++) {
        if (size[i] > size[longest]) longest = i;
        if (size[i] < size[shortest]) shortest = i;
    }
    if (longest == shortest) {
        return HOOK_CONTINUE;
    }
    float u[3] = {0.0f, 0.0f, 0.0f};
    float w[3] = {0.0f, 0.0f, 0.0f};
    u[longest] = 1.0f;
    w[shortest] = 1.0f;
    const float v[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2],
        u[0] * w[1] - u[1] * w[0]};

    // In sheath space the sword starts at p0, points along d and is thin along Y.
    const float c = cM_scos(cM_deg2s(33.1f));
    const float n = cM_ssin(cM_deg2s(33.1f));
    const float d[3] = {c, 0.0f, -n};
    const float y[3] = {0.0f, 1.0f, 0.0f};
    const float e[3] = {n, 0.0f, c};  // d x Y
    const float p0[3] = {-18.5f, 0.14f, 12.2f};
    const float mid[3] = {p0[0] + d[0] * 48.0f, p0[1], p0[2] + d[2] * 48.0f};
    const float center[3] = {
        (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};

    Mtx fit;
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 3; k++) {
            fit[r][k] = u[r] * d[k] + w[r] * y[k] + v[r] * e[k];
        }
        fit[r][3] = center[r] - (fit[r][0] * mid[0] + fit[r][1] * mid[1] + fit[r][2] * mid[2]);
    }

    mDoMtx_stack_c::copy(item->mpModel->getBaseTRMtx());
    mDoMtx_stack_c::concat(fit);
    link->mpSwMSheathModel->setBaseTRMtx(mDoMtx_stack_c::get());
    mDoMtx_stack_c::transM(p0[0], p0[1], p0[2]);
    mDoMtx_stack_c::XYZrotM(0, cM_deg2s(33.1f), 0);
    link->mpSwMModel->setBaseTRMtx(mDoMtx_stack_c::get());
    link->mpSwMModel->getModelData()->getMaterialNodePointer(0)->getShape()->hide();

    g_env_light.settingTevStruct(0, &item->current.pos, &item->tevStr);
    g_env_light.setLightTevColorType_MAJI(link->mpSwMSheathModel, &item->tevStr);
    g_env_light.setLightTevColorType_MAJI(link->mpSwMModel, &item->tevStr);
    dComIfGd_setListDark();
    mDoExt_modelUpdateDL(link->mpSwMSheathModel);
    mDoExt_modelUpdateDL(link->mpSwMModel);
    dComIfGd_setList();

    if (retval != nullptr) {
        *static_cast<int*>(retval) = 1;
    }
    return HOOK_SKIP_ORIGINAL;
}

// The sword in the Sacred Grove pedestal, noted each frame so its draw can be swapped.
J3DModel* g_grovePlaced = nullptr;
daObjMasterSword_c* g_groveSword = nullptr;

void find_grove_sword() {
    g_groveSword = nullptr;
    g_grovePlaced = nullptr;
    if (!early_sword_name()) {
        return;
    }
    g_groveSword =
        static_cast<daObjMasterSword_c*>(fopAcM_SearchByName(fpcNm_Obj_MasterSword_e));
    if (g_groveSword != nullptr) {
        g_grovePlaced = g_groveSword->mpModel;
    }
}

// Draw Link's Ordon blade in place of the pedestal's Master Sword.
HookAction on_model_draw_pre(ModContext*, void* args, void*, void*) {
    J3DModel*& model = mods::arg_ref<J3DModel*>(args, 0);
    if (g_grovePlaced == nullptr || model != g_grovePlaced || !early_sword_name()) {
        return HOOK_CONTINUE;
    }
    daAlink_c* link = static_cast<daAlink_c*>(daPy_getPlayerActorClass());
    if (link == nullptr || link->mpSwAModel == nullptr) {
        return HOOK_CONTINUE;
    }

    J3DJoint* there = model->getModelData()->getJointNodePointer(0);
    J3DJoint* mine = link->mpSwAModel->getModelData()->getJointNodePointer(0);
    const Vec lo = *there->getMin();
    const Vec hi = *there->getMax();
    const Vec from_lo = *mine->getMin();
    const Vec from_hi = *mine->getMax();
    const float size[3] = {hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    int longest = 0;
    int shortest = 0;
    for (int i = 1; i < 3; i++) {
        if (size[i] > size[longest]) longest = i;
        if (size[i] < size[shortest]) shortest = i;
    }
    if (longest == shortest) {
        return HOOK_CONTINUE;
    }

    // The blade goes into the stone, so point the tip whichever way is down.
    const MtxP base = model->getBaseTRMtx();
    const float sign = base[1][longest] > 0.0f ? -1.0f : 1.0f;
    float u[3] = {0.0f, 0.0f, 0.0f};
    float w[3] = {0.0f, 0.0f, 0.0f};
    u[longest] = sign;
    w[shortest] = 1.0f;
    const float v[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2],
        u[0] * w[1] - u[1] * w[0]};

    // Link's sword runs along +X and is thinnest along Y. Line the two hilt ends up.
    const float from[3] = {from_lo.x, (from_lo.y + from_hi.y) * 0.5f, (from_lo.z + from_hi.z) * 0.5f};
    float to[3] = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    const float low[3] = {lo.x, lo.y, lo.z};
    const float high[3] = {hi.x, hi.y, hi.z};
    to[longest] = sign > 0.0f ? low[longest] : high[longest];

    Mtx fit;
    for (int r = 0; r < 3; r++) {
        fit[r][0] = u[r];
        fit[r][1] = w[r];
        fit[r][2] = v[r];
        fit[r][3] = to[r] - (u[r] * from[0] + w[r] * from[1] + v[r] * from[2]);
    }
    mDoMtx_stack_c::copy(base);
    mDoMtx_stack_c::concat(fit);
    link->mpSwAModel->setBaseTRMtx(mDoMtx_stack_c::get());
    link->mpSwAModel->getModelData()->getMaterialNodePointer(0)->getShape()->show();
    g_env_light.setLightTevColorType_MAJI(link->mpSwAModel, &g_groveSword->tevStr);
    model = link->mpSwAModel;
    return HOOK_CONTINUE;
}

// The sword slot on the collection screen has its own picture.
void on_collect_cursor_post(ModContext*, void* args, void*, void*) {
    alignas(32) static u8 texture[0xC00];
    dMenu_Collect2D_c* menu = mods::arg<dMenu_Collect2D_c*>(args, 0);
    if (!early_sword_name() || !dComIfGs_isCollectSword(COLLECT_ORDON_SWORD)) {
        return;
    }
    J2DPane* pane = menu->mpScreen->search(MULTI_CHAR('ken_01'));
    if (pane == nullptr || pane->getTypeID() != 18) {
        return;
    }
    g_meter2_info.readItemTexture(dItemNo_MASTER_SWORD_e, texture,
        static_cast<J2DPicture*>(pane), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, -1);
}

// The early Master Sword: the game treats the Ordon sword as one.
void on_master_check_post(ModContext*, void*, void* retval, void*) {
    if (retval != nullptr && early_sword()) {
        *static_cast<BOOL*>(retval) = TRUE;
    }
}

// Early hero's bow, in the inventory from the start of the game.
void give_early_bow() {
    if (!get_bool(g_earlyBowVar) || dComIfGs_isItemFirstBit(dItemNo_BOW_e) || dComIfGp_event_runCheck())
    {
        return;
    }
    dComIfGs_setItem(SLOT_4, dItemNo_BOW_e);
    dComIfGs_setArrowMax(30);
    dComIfGs_setArrowNum(30);
    dComIfGs_onItemFirstBit(dItemNo_BOW_e);  // lets enemies drop arrows
}

// Older builds marked the Master Sword as collected after a hit. Really pulling it also
// records it as an obtained item, so a mark without that record is the bug.
void repair_master_flag() {
    if (get_bool(g_earlySwordVar) && dComIfGs_isCollectSword(COLLECT_MASTER_SWORD) &&
        !dComIfGs_isCollectSword(COLLECT_LIGHT_SWORD) &&
        !dComIfGs_isItemFirstBit(dItemNo_MASTER_SWORD_e) && !dComIfGp_event_runCheck())
    {
        dComIfGs_offCollectSword(COLLECT_MASTER_SWORD);
        svc_log->info(mod_ctx, "removed the wrongly set Master Sword flag");
    }
}

// While the early sword is on, only really receiving the Master Sword may mark it collected.
// The pedestal records the item first, so its mark still goes through.
HookAction on_collect_sword_pre(ModContext*, void* args, void*, void*) {
    if (mods::arg<u8>(args, 0) == COLLECT_MASTER_SWORD && get_bool(g_earlySwordVar) &&
        !dComIfGs_isItemFirstBit(dItemNo_MASTER_SWORD_e))
    {
        return HOOK_SKIP_ORIGINAL;
    }
    return HOOK_CONTINUE;
}

// Early Hylian shield, added on top of the story shields.
void give_early_shield() {
    if (!get_bool(g_earlyShieldVar) || dComIfGs_isItemFirstBit(dItemNo_HYLIA_SHIELD_e) ||
        dComIfGp_event_runCheck())
    {
        return;
    }
    dComIfGs_onItemFirstBit(dItemNo_HYLIA_SHIELD_e);
    dMeter2Info_setShield(dItemNo_HYLIA_SHIELD_e, false);
}

// Knocking the Ordon shield off the wall equips it; put the Hylian shield back.
void on_get_wall_shield_post(ModContext*, void*, void*, void*) {
    if (get_bool(g_earlyShieldVar) && dComIfGs_isItemFirstBit(dItemNo_HYLIA_SHIELD_e)) {
        dMeter2Info_setShield(dItemNo_HYLIA_SHIELD_e, false);
    }
}

// With the bow already given, its dungeon chest holds 30 arrows instead.
bool bow_chest(ModContext*, const ItemCheckInfo* info, ItemCheckResolution* out, void*) {
    if (info == nullptr || out == nullptr || info->vanilla_item != dItemNo_BOW_e ||
        !get_bool(g_earlyBowVar) || !dComIfGs_isItemFirstBit(dItemNo_BOW_e))
    {
        return false;
    }
    out->item = dItemNo_ARROW_30_e;
    out->display_item = dItemNo_NONE_e;
    return true;
}

// Picking up the real bow later must not shrink a bigger quiver.
u8 g_quiver = 0;

HookAction on_get_bow_pre(ModContext*, void*, void*, void*) {
    g_quiver = dComIfGs_getArrowMax();
    return HOOK_CONTINUE;
}

void on_get_bow_post(ModContext*, void*, void*, void*) {
    if (g_quiver > 30) {
        dComIfGs_setArrowMax(g_quiver);
        dComIfGs_setArrowNum(g_quiver);
    }
}

// Draws a copy of the lantern meter under the hearts.
// White = filling, green = full and ready, gold = Sol on.
void on_meter_draw_post(ModContext*, void* args, void*, void*) {
    dMeter2Draw_c* meter = mods::arg<dMeter2Draw_c*>(args, 0);
    if (mods::arg<u8>(args, 1) != 2 || !get_bool(g_meterVar)) {
        return;
    }
    daAlink_c* link = static_cast<daAlink_c*>(dComIfGp_getPlayer(0));
    if (link == nullptr || !sol_available(link) || dComIfGp_isPauseFlag() ||
        dComIfGp_event_runCheck())
    {
        return;
    }

    // Show and fade together with the hearts, for example after a loading zone.
    float hud = meter->mpLifeParent->getAlphaRate();
    if (hud <= 0.0f) {
        return;
    }
    if (hud > 1.0f) {
        hud = 1.0f;
    }

    const float fill = static_cast<float>(g_solCharge) / kSolMax;
    meter->mpMagicParent->setAlphaRate(hud);
    if (sol_on()) {
        meter->mpMagicMeter->setBlackWhite(JUtility::TColor(255, 255, 140, 255),
                                           JUtility::TColor(230, 170, 0, 255));
    } else if (g_solCharge >= kSolMax) {
        meter->mpMagicMeter->setBlackWhite(JUtility::TColor(190, 255, 190, 255),
                                           JUtility::TColor(20, 200, 40, 255));
    } else {
        meter->mpMagicMeter->setBlackWhite(JUtility::TColor(255, 255, 255, 255),
                                           JUtility::TColor(210, 210, 210, 255));
    }
    meter->mpMagicMeter->setAlphaRate(hud);
    meter->mpMagicFrameL->setAlphaRate(hud);
    meter->mpMagicFrameR->setAlphaRate(hud);
    meter->mpMagicMeter->resize(fill * meter->mpMagicMeter->getInitSizeX(),
                                meter->mpMagicMeter->getInitSizeY());
    meter->mpMagicFrameR->move(meter->mpMagicFrameR->getInitPosX(),
                               meter->mpMagicFrameL->getInitPosY());
    meter->mpMagicBase->resize(meter->mpMagicBase->getInitSizeX(),
                               meter->mpMagicBase->getInitSizeY());
    // Follow the game's HUD size setting, like the hearts do.
    const float size = 0.6f * meter->mpLifeParent->getPanePtr()->mScaleX;
    meter->mpMagicParent->scale(size, size);
    meter->mpMagicParent->paneTrans(g_meterX, g_meterY);
    meter->mpKanteraScreen->draw(0.0f, 0.0f, dComIfGp_getCurrentGrafPort());

    // Nudge the meter so that next frame it sits under the last row of hearts.
    const bool twoRows = dComIfGs_getMaxLife() / 5 > 10;
    Vec left = meter->mpLifeParts[0]->getPanePtr()->getGlbVtx(0);
    Vec row = meter->mpLifeParts[twoRows ? 10 : 0]->getPanePtr()->getGlbVtx(2);
    Vec top = meter->mpMagicBase->getPanePtr()->getGlbVtx(0);
    Vec bottom = meter->mpMagicBase->getPanePtr()->getGlbVtx(2);
    float targetY = row.y + 2.0f;
    // Make room while the game shows its own bar there (lantern oil, breath, magic).
    if (meter->getMeterGaugeAlphaRate(1) > 0.0f || meter->getMeterGaugeAlphaRate(2) > 0.0f)
    {
        targetY += (bottom.y - top.y) * 1.4f;
    }
    // The bar's end cap sticks out left of its base, so push it in to meet the hearts.
    const float capWidth = 12.0f * meter->mpLifeParent->getPanePtr()->mScaleX;
    g_meterX += left.x + capWidth - top.x;
    g_meterY += targetY - top.y;
}

ModResult register_toggle(const char* name, bool fallback, ConfigVarHandle& handle) {
    ConfigVarDesc desc = CONFIG_VAR_DESC_INIT;
    desc.name = name;
    desc.type = CONFIG_VAR_BOOL;
    desc.default_bool = fallback;
    return svc_config->register_var(mod_ctx, &desc, &handle);
}

void add_toggle(UiElementHandle panel, const char* label, const char* help, ConfigVarHandle var) {
    UiControlDesc desc{};
    desc.struct_size = sizeof(desc);
    desc.kind = UI_CONTROL_TOGGLE;
    desc.label = label;
    desc.help_rml = help;
    desc.binding = UI_BINDING_CONFIG_VAR;
    desc.config_var = var;
    svc_ui->pane_add_control(mod_ctx, panel, &desc, nullptr);
}

}  // namespace

extern "C" {

MOD_EXPORT ModResult mod_initialize(ModError*) {
    if (register_toggle("light_sword", true, g_enabledVar) != MOD_OK ||
        register_toggle("light_damage", true, g_damageVar) != MOD_OK ||
        register_toggle("early_unlock", false, g_earlyVar) != MOD_OK ||
        register_toggle("sol_button", true, g_buttonVar) != MOD_OK ||
        register_toggle("sol_meter", true, g_meterVar) != MOD_OK ||
        register_toggle("sol_unlimited", false, g_unlimitedVar) != MOD_OK ||
        register_toggle("bow_after_clear", false, g_bowLockVar) != MOD_OK ||
        register_toggle("magic_potion", false, g_potionVar) != MOD_OK ||
        register_toggle("game_beaten", false, g_beatenVar) != MOD_OK ||
        register_toggle("early_master_sword", false, g_earlySwordVar) != MOD_OK ||
        register_toggle("early_bow", false, g_earlyBowVar) != MOD_OK ||
        register_toggle("early_hylian_shield", false, g_earlyShieldVar) != MOD_OK)
    {
        svc_log->error(mod_ctx, "failed to register settings");
        return MOD_ERROR;
    }

    ModResult result = mods::hook::add_post<CheckLightSwordMtrl>(on_light_sword_check_post);
    if (result == MOD_OK) {
        result = mods::hook::add_pre<CcAtCheck>(on_damage_pre);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<CcAtCheck>(on_damage_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_pre<HandleWolfHowl>(on_wolf_howl_pre);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<DrawKanteraScreen>(on_meter_draw_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_pre<UpperActionBow>(on_bow_action_pre);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<ArrowShooting>(on_arrow_shot_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_pre<AlinkDraw>(on_link_draw_pre);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<AlinkDraw>(on_link_draw_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_pre<BottleDrink>(on_drink_pre);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<BottleDrink>(on_drink_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<BottleModel>(on_bottle_model_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<MasterSwordCheck>(on_master_check_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_pre<GetBow>(on_get_bow_pre);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<GetBow>(on_get_bow_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_pre<ItemIcon>(on_item_icon_pre);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<CollectCursor>(on_collect_cursor_post);
    }
    svc_item->set_check_resolver(mod_ctx, nullptr, bow_chest, nullptr, nullptr);
    if (result == MOD_OK) {
        result = mods::hook::add_post<GetWallShield>(on_get_wall_shield_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_pre<CollectSword>(on_collect_sword_pre);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_pre<CollectName>(on_collect_name_pre);
    }
    // Cosmetic only, so a failure here must not stop the rest of the mod loading.
    if (mods::hook::add_pre<ItemDraw>(on_item_draw_pre) != MOD_OK) {
        svc_log->error(mod_ctx, "couch sword hook failed");
    }
    // Cosmetic only as well.
    if (mods::hook::add_pre<ModelDraw>(on_model_draw_pre) != MOD_OK) {
        svc_log->error(mod_ctx, "grove sword hook failed");
    }
    register_magic_text();
    register_sword_text();
    if (result != MOD_OK) {
        svc_log->error(mod_ctx, "failed to install hooks");
        return result;
    }

    UiModsPanelDesc panel = UI_MODS_PANEL_DESC_INIT;
    panel.build = [](ModContext*, UiElementHandle pane, void*, ModError*) -> ModResult {
        add_toggle(pane, "Light Sword outside the Palace of Twilight",
            "Works once you have earned the Light Sword.", g_enabledVar);
        add_toggle(pane, "Activate before unlocking",
            "Gives the Master Sword the effect early. Not inside the Palace.", g_earlyVar);
        add_toggle(pane, "Light Sword damage",
            "Off keeps normal Master Sword damage outside the Palace.", g_damageVar);
        add_toggle(pane, "R + X switches Sol",
            "Hold R and press X. With the meter, only when it is full.", g_buttonVar);
        add_toggle(pane, "Sol capacity meter",
            "Stays on until empty. Refill with the Master Sword.", g_meterVar);
        add_toggle(pane, "Unlimited Sol meter",
            "Never runs out. R + X turns Sol on and off at any time.", g_unlimitedVar);
        add_toggle(pane, "Zelda's bow only after beating the game",
            "Off lets you use it as soon as you have the hero's bow.", g_bowLockVar);
        add_toggle(pane, "Magic potion",
            "Blue potion, blue and purple jelly refill Sol instead.", g_potionVar);
        add_toggle(pane, "Early Master Sword",
            "The Ordon sword looks and hits like it until you earn the real one.", g_earlySwordVar);
        add_toggle(pane, "Early hero's bow",
            "Get the bow at the start of the game. Back up your save: it stays.", g_earlyBowVar);
        add_toggle(pane, "Early Hylian shield",
            "Get the Hylian shield at the start of the game. Back up your save: it stays.",
            g_earlyShieldVar);
        return MOD_OK;
    };
    return svc_ui->register_mods_panel(mod_ctx, &panel);
}

MOD_EXPORT ModResult mod_update(ModError*) {
    return MOD_OK;
}

MOD_EXPORT ModResult mod_shutdown(ModError*) {
    set_arrow_light(nullptr);
    for (Shock& shock : g_shocks) end_shock(shock);
    // Give the game its own effect slots back.
    JPAEmitterManager* manager = dPa_control_c::getEmitterManager();
    if (manager != nullptr && manager->pResMgrAry == g_resSlots) {
        manager->forceDeleteAllEmitter();
        g_gameSlots[0] = g_resSlots[0];
        g_gameSlots[1] = g_resSlots[1];
        manager->pResMgrAry = g_gameSlots;
        manager->ridMax = 2;
    }
    return MOD_OK;
}

}
