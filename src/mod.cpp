// Light Sword Toggle: use the Light Sword outside the Palace of Twilight,
// with an R + X Sol switch and a Sol capacity meter.
#include <cstdio>
#include <cstring>

#include "mods/service.hpp"
#include "mods/svc/config.h"
#include "mods/svc/hook.hpp"
#include "mods/svc/log.h"
#include "mods/svc/ui.h"

#include "JSystem/J2DGraph/J2DGrafContext.h"
#include "JSystem/J2DGraph/J2DScreen.h"
#include "d/actor/d_a_alink.h"
#include "d/d_cc_d.h"
#include "d/d_cc_uty.h"
#include "d/d_com_inf_game.h"
#include "d/d_meter2_draw.h"
#include "d/d_pane_class.h"
#include "d/d_stage.h"
#include "f_op/f_op_actor_mng.h"
#include "m_Do/m_Do_controller_pad.h"

DEFINE_MOD();
IMPORT_SERVICE(LogService, svc_log);
IMPORT_SERVICE(HookService, svc_hook);
IMPORT_SERVICE(ConfigService, svc_config);
IMPORT_SERVICE(UiService, svc_ui);

DEFINE_HOOK(&daAlink_c::checkLightSwordMtrl, CheckLightSwordMtrl);
DEFINE_HOOK(cc_at_check, CcAtCheck);
DEFINE_HOOK(&daAlink_c::setStickData, SetStickData);
DEFINE_HOOK(&dMeter2Draw_c::drawKanteraScreen, DrawKanteraScreen);

namespace {

// Full meter, in enemy health points (about 30 normal Master Sword slashes).
constexpr int kSolMax = 600;

ConfigVarHandle g_enabledVar = 0;
ConfigVarHandle g_damageVar = 0;
ConfigVarHandle g_earlyVar = 0;
ConfigVarHandle g_buttonVar = 0;
ConfigVarHandle g_meterVar = 0;

bool g_solOn = true;       // R + X switch
int g_solCharge = kSolMax;
bool g_forced = false;     // glow is on because of this mod
dCcD_GObjInf* g_masked = nullptr;
int g_healthBefore = 0;
bool g_swordHit = false;
float g_meterX = 0.0f;
float g_meterY = 40.0f;

bool get_bool(ConfigVarHandle var) {
    bool value = false;
    return svc_config->get_bool(mod_ctx, var, &value) == MOD_OK && value;
}

// Master Sword in hand, and the options say this save may use Sol.
bool sol_usable(daAlink_c* link) {
    if (link->checkWolf() || !link->checkMasterSwordEquip()) {
        return false;
    }
    if (dComIfGs_isCollectSword(COLLECT_LIGHT_SWORD)) {
        return get_bool(g_enabledVar) && daPy_py_c::checkLightMasterSwordEquip();
    }
    // Early activation stays off inside the Palace of Twilight (D_MN08).
    return get_bool(g_earlyVar) &&
           std::strncmp(dComIfGp_getStartStageName(), "D_MN08", 6) != 0;
}

void on_light_sword_check_post(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    g_forced = false;

    // The game has already turned it on.
    if (link->checkNoResetFlg3(daPy_py_c::FLG3_UNK_100000) || !sol_usable(link)) {
        return;
    }
    if (get_bool(g_buttonVar) && !g_solOn) {
        return;
    }
    if (get_bool(g_meterVar) && g_solCharge <= 0) {
        return;
    }
    // Leave the Ganondorf horseback fight as it is.
    if (fopAcM_SearchByName(fpcNm_B_GND_e) != nullptr) {
        return;
    }

    link->onNoResetFlg3(daPy_py_c::FLG3_UNK_100000);
    g_forced = true;
}

// R + X switches Sol on and off, and stops X from using its item.
void on_stick_data_post(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);

    // Temporary button test: write what the game sees to the log.
    static bool hookSeen = false;
    static bool rWasHeld = false;
    const bool lockR = mDoCPd_c::getHoldLockR(PAD_1);
    const bool clickR = mDoCPd_c::getHoldR(PAD_1);
    const bool xPressed = mDoCPd_c::getTrigX(PAD_1);
    if (!hookSeen) {
        hookSeen = true;
        svc_log->info(mod_ctx, "SOLTEST input hook is running");
    }
    if (xPressed || ((lockR || clickR) && !rWasHeld)) {
        char line[128];
        std::snprintf(line, sizeof(line), "SOLTEST X=%d lockR=%d R=%d item=%d usable=%d sol=%d",
            static_cast<int>(xPressed), static_cast<int>(lockR), static_cast<int>(clickR),
            static_cast<int>(link->mEquipItem), static_cast<int>(sol_usable(link)),
            static_cast<int>(g_solOn));
        svc_log->info(mod_ctx, line);
    }
    rWasHeld = lockR || clickR;

    // Only with the sword drawn (0x103). Stowing it never changes the switch.
    if (!get_bool(g_buttonVar) || !sol_usable(link) || link->mEquipItem != 0x103 ||
        (!mDoCPd_c::getHoldLockR(PAD_1) && !mDoCPd_c::getHoldR(PAD_1)))
    {
        return;
    }
    if (mDoCPd_c::getTrigX(PAD_1)) {
        if (g_solOn) {
            g_solOn = false;
        } else if (!get_bool(g_meterVar) || g_solCharge > 0) {
            g_solOn = true;
        }
    }
    link->mItemTrigger &= ~daAlink_c::BTN_X;
    link->mItemButton &= ~daAlink_c::BTN_X;
}

HookAction on_damage_pre(ModContext*, void* args, void*, void*) {
    fopAc_ac_c* enemy = mods::arg<fopAc_ac_c*>(args, 0);
    dCcU_AtInfo* info = mods::arg<dCcU_AtInfo*>(args, 1);
    g_masked = nullptr;
    g_swordHit = false;
    if (enemy == nullptr || info == nullptr || info->mpCollider == nullptr) {
        return HOOK_CONTINUE;
    }

    dCcD_GObjInf* collider = static_cast<dCcD_GObjInf*>(info->mpCollider);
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
    if (g_masked != nullptr) {
        g_masked->SetAtMtrl(dCcD_MTRL_LIGHT);
        g_masked = nullptr;
    }
    if (!g_swordHit) {
        return;
    }
    g_swordHit = false;

    fopAc_ac_c* enemy = mods::arg<fopAc_ac_c*>(args, 0);
    daAlink_c* link = static_cast<daAlink_c*>(dComIfGp_getPlayer(0));
    if (!get_bool(g_meterVar) || link == nullptr || !sol_usable(link)) {
        return;
    }

    // Temporary test: write each sword hit's numbers to the log.
    char line[96];
    std::snprintf(line, sizeof(line), "SOLHIT before=%d after=%d glow=%d meter=%d",
        g_healthBefore, static_cast<int>(enemy->health), static_cast<int>(g_forced),
        g_solCharge);
    svc_log->info(mod_ctx, line);

    // Overkill does not count.
    int after = enemy->health > 0 ? enemy->health : 0;
    int removed = g_healthBefore - after;
    if (removed <= 0) {
        return;
    }

    if (g_forced) {
        g_solCharge -= removed;
        if (g_solCharge <= 0) {
            g_solCharge = 0;
            g_solOn = false;  // turn back on by hand with R + X
        }
    } else if (!link->checkNoResetFlg3(daPy_py_c::FLG3_UNK_100000)) {
        g_solCharge += removed;
        if (g_solCharge > kSolMax) {
            g_solCharge = kSolMax;
        }
    }
}

// Draws a copy of the lantern meter under the sword icon: gold = on, white = off.
void on_meter_draw_post(ModContext*, void* args, void*, void*) {
    dMeter2Draw_c* meter = mods::arg<dMeter2Draw_c*>(args, 0);
    if (mods::arg<u8>(args, 1) != 2 || !get_bool(g_meterVar)) {
        return;
    }
    daAlink_c* link = static_cast<daAlink_c*>(dComIfGp_getPlayer(0));
    if (link == nullptr || !sol_usable(link) || dComIfGp_isPauseFlag() ||
        dComIfGp_event_runCheck())
    {
        return;
    }

    const bool swordIconShown = meter->mpButtonParent->getPanePtr()->isVisible();
    if (!swordIconShown) {
        g_meterX = 0.0f;
        g_meterY = 40.0f;
    }

    const float fill = static_cast<float>(g_solCharge) / kSolMax;
    meter->mpMagicParent->setAlphaRate(1.0f);
    // The game keeps its own Light Sword lit in the Palace of Twilight.
    const bool inPalace = std::strncmp(dComIfGp_getStartStageName(), "D_MN08", 6) == 0;
    const bool switchedOn =
        inPalace || ((!get_bool(g_buttonVar) || g_solOn) && g_solCharge > 0);
    if (switchedOn) {
        meter->mpMagicMeter->setBlackWhite(JUtility::TColor(255, 255, 140, 255),
                                           JUtility::TColor(230, 170, 0, 255));
    } else {
        meter->mpMagicMeter->setBlackWhite(JUtility::TColor(255, 255, 255, 255),
                                           JUtility::TColor(210, 210, 210, 255));
    }
    meter->mpMagicMeter->setAlphaRate(1.0f);
    meter->mpMagicFrameL->setAlphaRate(1.0f);
    meter->mpMagicFrameR->setAlphaRate(1.0f);
    meter->mpMagicMeter->resize(fill * meter->mpMagicMeter->getInitSizeX(),
                                meter->mpMagicMeter->getInitSizeY());
    meter->mpMagicFrameR->move(meter->mpMagicFrameR->getInitPosX(),
                               meter->mpMagicFrameL->getInitPosY());
    meter->mpMagicBase->resize(meter->mpMagicBase->getInitSizeX(),
                               meter->mpMagicBase->getInitSizeY());
    meter->mpMagicParent->scale(0.6f, 0.6f);
    meter->mpMagicParent->paneTrans(g_meterX, g_meterY);
    meter->mpKanteraScreen->draw(0.0f, 0.0f, dComIfGp_getCurrentGrafPort());

    // Nudge the meter so that next frame it sits under the sword icon.
    if (swordIconShown) {
        Vec now = meter->mpMagicBase->getPanePtr()->getGlbVtx(0);
        Vec icon = meter->mpItemB->getPanePtr()->getGlbVtx(2);
        g_meterX += icon.x - now.x;
        g_meterY += icon.y - now.y;
    }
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
        register_toggle("sol_meter", true, g_meterVar) != MOD_OK)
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
        result = mods::hook::add_post<SetStickData>(on_stick_data_post);
    }
    if (result == MOD_OK) {
        result = mods::hook::add_post<DrawKanteraScreen>(on_meter_draw_post);
    }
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
            "Hold R and press X with the Master Sword.", g_buttonVar);
        add_toggle(pane, "Sol capacity meter",
            "Sol drains with damage dealt and recharges while off.", g_meterVar);
        return MOD_OK;
    };
    return svc_ui->register_mods_panel(mod_ctx, &panel);
}

MOD_EXPORT ModResult mod_update(ModError*) {
    return MOD_OK;
}

MOD_EXPORT ModResult mod_shutdown(ModError*) {
    return MOD_OK;
}

}
