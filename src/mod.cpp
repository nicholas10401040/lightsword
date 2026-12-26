// Light Sword Toggle: use the Light Sword's powers outside the Palace of Twilight.
#include <cstring>

#include "mods/service.hpp"
#include "mods/svc/config.h"
#include "mods/svc/hook.hpp"
#include "mods/svc/log.h"
#include "mods/svc/ui.h"

#include "d/actor/d_a_alink.h"
#include "d/d_cc_d.h"
#include "d/d_cc_uty.h"
#include "d/d_com_inf_game.h"
#include "d/d_stage.h"
#include "f_op/f_op_actor_mng.h"

DEFINE_MOD();
IMPORT_SERVICE(LogService, svc_log);
IMPORT_SERVICE(HookService, svc_hook);
IMPORT_SERVICE(ConfigService, svc_config);
IMPORT_SERVICE(UiService, svc_ui);

DEFINE_HOOK(&daAlink_c::checkLightSwordMtrl, CheckLightSwordMtrl);
DEFINE_HOOK(cc_at_check, CcAtCheck);

namespace {

ConfigVarHandle g_enabledVar = 0;
ConfigVarHandle g_damageVar = 0;
ConfigVarHandle g_earlyVar = 0;

// True only while the glow is on because of this mod.
bool g_forced = false;
// Collider whose Light material is hidden during one damage check.
dCcD_GObjInf* g_masked = nullptr;

bool get_bool(ConfigVarHandle var) {
    bool value = false;
    return svc_config->get_bool(mod_ctx, var, &value) == MOD_OK && value;
}

void on_light_sword_check_post(ModContext*, void* args, void*, void*) {
    daAlink_c* link = mods::arg<daAlink_c*>(args, 0);
    g_forced = false;

    // The game has already turned it on.
    if (link->checkNoResetFlg3(daPy_py_c::FLG3_UNK_100000)) {
        return;
    }
    if (!link->checkMasterSwordEquip()) {
        return;
    }

    if (dComIfGs_isCollectSword(COLLECT_LIGHT_SWORD)) {
        if (!get_bool(g_enabledVar) || !daPy_py_c::checkLightMasterSwordEquip()) {
            return;
        }
    } else {
        // Early activation stays off inside the Palace of Twilight (D_MN08).
        if (!get_bool(g_earlyVar) ||
            std::strncmp(dComIfGp_getStartStageName(), "D_MN08", 6) == 0)
        {
            return;
        }
    }

    // Leave the Ganondorf horseback fight as it is.
    if (fopAcM_SearchByName(fpcNm_B_GND_e) != nullptr) {
        return;
    }

    link->onNoResetFlg3(daPy_py_c::FLG3_UNK_100000);
    g_forced = true;
}

// With bonus damage off, hits are worked out like normal Master Sword hits.
HookAction on_damage_pre(ModContext*, void* args, void*, void*) {
    dCcU_AtInfo* info = mods::arg<dCcU_AtInfo*>(args, 1);
    g_masked = nullptr;
    if (!g_forced || get_bool(g_damageVar) || info == nullptr || info->mpCollider == nullptr) {
        return HOOK_CONTINUE;
    }

    dCcD_GObjInf* collider = static_cast<dCcD_GObjInf*>(info->mpCollider);
    // Sword hits only, so Light Arrows are never touched.
    if (collider->ChkAtType(AT_TYPE_NORMAL_SWORD) && collider->GetAtMtrl() == dCcD_MTRL_LIGHT) {
        collider->SetAtMtrl(dCcD_MTRL_NONE);
        g_masked = collider;
    }
    return HOOK_CONTINUE;
}

void on_damage_post(ModContext*, void*, void*, void*) {
    if (g_masked != nullptr) {
        g_masked->SetAtMtrl(dCcD_MTRL_LIGHT);
        g_masked = nullptr;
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
        register_toggle("early_unlock", false, g_earlyVar) != MOD_OK)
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