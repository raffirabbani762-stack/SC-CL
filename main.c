#include "types.h"
#include "constants.h"
#include "intrinsics.h"
#include "natives.h"
#include "common.h"

#define CRUISER_MODEL "police"
#define COP_MODEL "s_m_y_cop_01"
#define FOLLOW_GAP 5.0f
#define SPAWN_OFFSET 10.0f
#define TELEPORT_DIST 35.0f
#define TELEPORT_DIST_FAST 20.0f
#define POWER_BOOST 1.6f
#define TOP_SPEED_BOOST 30.0f
#define COMBAT_COOLDOWN 8000
#define THREAT_RADIUS 60.0f
#define VOICE_INTERVAL 2500
#define REPAIR_INTERVAL 10000

int e_mode = 0;
Vehicle e_veh = 0;
Ped e_driver = 0, e_pass = 0;
Blip e_blip = 0;
int e_retryAt = 0, e_loadDeadline = 0, e_nextThink = 0;
int e_blipNext = 0;
bool e_blipRed = true;
bool e_siren = false, e_held = false;
int e_taskRefreshAt = 0, e_brakeUntil = 0, e_obstacleCool = 0;
int e_stuckSince = 0, e_flipSince = 0;
int e_lastCombat = 0, e_nextCombatTask = 0, e_returnAt = 0;
bool e_leaveIssued = false, e_returnIssued = false;
int e_nextVoice = 0, e_hornUntil = 0, e_hornCooldown = 0, e_lastMoving = 0;
int e_nextRepair = 0, e_nextScan = 0, e_nextShoot = 0;
Ped e_threatPed = 0;
bool e_shooting = false;

typedef struct {
    bool active;
    Vehicle veh;
    Ped driver;
    int stage;
    int t0, nextBrake, talkEnd, nextLine, holdEnd, aimLast, nextHands, nextStill;
    Vector3 spot;
} TrafficStop;
TrafficStop ts_stops[4];
int ts_nextThink = 0, ts_lastFire = 0;
bool ts_comboHeld = false;

typedef struct {
    Ped ped;
    int nextVoice, nextTP, nextWeapon, nextTask, nextLeave, nextShoot;
    bool inCar, shooting;
    Vehicle enterVeh;
    int seatWant, enterAt, modeApplied;
} Bodyguard;
Bodyguard bg_guards[2];
int bg_retryAt = 0, bg_nextThink = 0, bg_nextScan = 0;
Ped bg_threat = 0;
int bg_mode = 0;
int bg_lastGun = 0, bg_lastMelee = 0;
Vehicle bg_pvConfirmed = 0, bg_pvCandidate = 0;
int bg_pvSince = 0;

int lc_nextScan = 0, lc_nextArg = 0, lc_nextPhone = 0;
Vehicle lc_vehs[8];
int lc_horns[8];
int pr_nextRepair = 0;

void Notify(char* msg) {
    UI::_SET_NOTIFICATION_TEXT_ENTRY("STRING");
    UI::_ADD_TEXT_COMPONENT_STRING(msg);
    UI::_DRAW_NOTIFICATION(false, false);
}

float DistEnt(Entity a, Entity b) {
    if (!ENTITY::DOES_ENTITY_EXIST(a) || !ENTITY::DOES_ENTITY_EXIST(b)) return 9999.0f;
    Vector3 ca = ENTITY::GET_ENTITY_COORDS(a, true);
    Vector3 cb = ENTITY::GET_ENTITY_COORDS(b, true);
    return GAMEPLAY::GET_DISTANCE_BETWEEN_COORDS(ca.x, ca.y, ca.z, cb.x, cb.y, cb.z, true);
}

void RandomizeCopLook(Ped p) {
    PED::SET_PED_RANDOM_COMPONENT_VARIATION(p, 0);
    int nVest = PED::GET_NUMBER_OF_PED_DRAWABLE_VARIATIONS(p, 9);
    if (nVest > 1) {
        int d = GAMEPLAY::GET_RANDOM_INT_IN_RANGE(1, nVest);
        int tx = PED::GET_NUMBER_OF_PED_TEXTURE_VARIATIONS(p, 9, d);
        PED::SET_PED_COMPONENT_VARIATION(p, 9, d, (tx > 1) ? GAMEPLAY::GET_RANDOM_INT_IN_RANGE(0, tx) : 0, 0);
    }
}

Ped ScanRedBlipThreat(Ped pped, Ped ignore1, Ped ignore2) {
    Ped best = 0;
    float bestD = THREAT_RADIUS;
    Blip blip = UI::GET_FIRST_BLIP_INFO_ID(1);
    int guard = 0;
    while (blip != 0 && guard < 100) {
        guard++;
        if (UI::DOES_BLIP_EXIST(blip)) {
            int col = UI::GET_BLIP_COLOUR(blip);
            if ((col == 1 || UI::GET_BLIP_HUD_COLOUR(blip) == 6) && UI::GET_BLIP_INFO_ID_TYPE(blip) == 2) {
                Ped ped = UI::GET_BLIP_INFO_ID_ENTITY_INDEX(blip);
                if (ENTITY::DOES_ENTITY_EXIST(ped) && ped != pped && ped != ignore1 && ped != ignore2 && !ENTITY::IS_ENTITY_DEAD(ped)) {
                    int rel = PED::GET_RELATIONSHIP_BETWEEN_PEDS(pped, ped);
                    if (rel >= 3) {
                        float d = DistEnt(pped, ped);
                        if (d < bestD) { best = ped; bestD = d; }
                    }
                }
            }
        }
        blip = UI::GET_NEXT_BLIP_INFO_ID(1);
    }
    return best;
}

void EscortCleanup() {
    if (e_blip != 0 && UI::DOES_BLIP_EXIST(e_blip)) UI::REMOVE_BLIP(&e_blip);
    e_blip = 0;
    if (ENTITY::DOES_ENTITY_EXIST(e_driver)) { AI::CLEAR_PED_TASKS_IMMEDIATELY(e_driver); ENTITY::DELETE_ENTITY(&e_driver); }
    if (ENTITY::DOES_ENTITY_EXIST(e_pass))   { AI::CLEAR_PED_TASKS_IMMEDIATELY(e_pass);   ENTITY::DELETE_ENTITY(&e_pass); }
    if (ENTITY::DOES_ENTITY_EXIST(e_veh))    { ENTITY::DELETE_ENTITY(&e_veh); }
    e_driver = 0; e_pass = 0; e_veh = 0;
    e_mode = 0; e_siren = false; e_held = false;
    e_leaveIssued = false; e_returnIssued = false;
}

void SetupCop(Ped p) {
    Hash playerGrp = GAMEPLAY::GET_HASH_KEY("PLAYER");
    Hash rifle = GAMEPLAY::GET_HASH_KEY("WEAPON_CARBINERIFLE");
    Hash flash = GAMEPLAY::GET_HASH_KEY("COMPONENT_AT_AR_FLSH");

    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(p, true, true);
    ENTITY::SET_ENTITY_INVINCIBLE(p, true);
    PED::SET_PED_DIES_WHEN_INJURED(p, false);
    PED::SET_PED_CAN_RAGDOLL(p, false);
    PED::SET_PED_SUFFERS_CRITICAL_HITS(p, false);
    PED::SET_PED_CAN_BE_DRAGGED_OUT(p, false);
    PED::SET_PED_CONFIG_FLAG(p, 32, false);
    PED::SET_PED_RELATIONSHIP_GROUP_HASH(p, playerGrp);
    PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, true);
    PED::SET_PED_FLEE_ATTRIBUTES(p, 0, false);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 1, true);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 2, true);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 3, false);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 5, true);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 46, true);
    PED::SET_PED_COMBAT_ABILITY(p, 2);
    PED::SET_PED_ACCURACY(p, 65);
    PED::SET_PED_KEEP_TASK(p, true);
    AI::SET_DRIVER_ABILITY(p, 1.0f);
    AI::SET_DRIVER_AGGRESSIVENESS(p, 0.8f);
    RandomizeCopLook(p);

    WEAPON::GIVE_WEAPON_TO_PED(p, rifle, 9999, false, true);
    WEAPON::GIVE_WEAPON_COMPONENT_TO_PED(p, rifle, flash);
    WEAPON::SET_CURRENT_PED_WEAPON(p, rifle, true);
    WEAPON::SET_PED_INFINITE_AMMO(p, true, rifle);
}

bool SpawnEscort(Ped pped) {
    Hash hVeh = GAMEPLAY::GET_HASH_KEY(CRUISER_MODEL);
    Hash hCop = GAMEPLAY::GET_HASH_KEY(COP_MODEL);
    Vehicle pveh = PED::GET_VEHICLE_PED_IS_IN(pped, false);
    Entity ref = ENTITY::DOES_ENTITY_EXIST(pveh) ? pveh : pped;
    Vector3 pos = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(ref, 0.0f, -SPAWN_OFFSET, 0.0f);
    float hd = ENTITY::GET_ENTITY_HEADING(ref);

    e_veh = VEHICLE::CREATE_VEHICLE(hVeh, pos.x, pos.y, pos.z, hd, false, false);
    if (!ENTITY::DOES_ENTITY_EXIST(e_veh)) return false;

    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(e_veh, true, true);
    ENTITY::SET_ENTITY_INVINCIBLE(e_veh, true);
    ENTITY::SET_ENTITY_PROOFS(e_veh, true, true, true, true, true, true, true, true);
    VEHICLE::SET_VEHICLE_STRONG(e_veh, true);
    VEHICLE::SET_VEHICLE_CAN_BREAK(e_veh, false);
    VEHICLE::SET_VEHICLE_TYRES_CAN_BURST(e_veh, false);
    VEHICLE::_SET_VEHICLE_CHEAT_POWER_INCREASE(e_veh, POWER_BOOST);
    VEHICLE::_MODIFY_VEHICLE_TOP_SPEED(e_veh, TOP_SPEED_BOOST);
    VEHICLE::SET_VEHICLE_ON_GROUND_PROPERLY(e_veh);

    e_driver = PED::CREATE_PED_INSIDE_VEHICLE(e_veh, 6, hCop, -1, false, false);
    e_pass   = PED::CREATE_PED_INSIDE_VEHICLE(e_veh, 6, hCop, 0, false, false);
    if (!ENTITY::DOES_ENTITY_EXIST(e_driver) || !ENTITY::DOES_ENTITY_EXIST(e_pass)) {
        EscortCleanup();
        return false;
    }
    SetupCop(e_driver);
    SetupCop(e_pass);
    VEHICLE::SET_VEHICLE_ENGINE_ON(e_veh, true, true, false);

    e_blip = UI::ADD_BLIP_FOR_ENTITY(e_veh);
    UI::SET_BLIP_SPRITE(e_blip, 56);
    UI::SET_BLIP_SCALE(e_blip, 0.6f);
    UI::SET_BLIP_COLOUR(e_blip, 1);
    UI::BEGIN_TEXT_COMMAND_SET_BLIP_NAME("STRING");
    UI::_ADD_TEXT_COMPONENT_STRING("Police Escort");
    UI::END_TEXT_COMMAND_SET_BLIP_NAME(e_blip);

    STREAMING::SET_MODEL_AS_NO_LONGER_NEEDED(hVeh);
    STREAMING::SET_MODEL_AS_NO_LONGER_NEEDED(hCop);
    int t0 = GAMEPLAY::GET_GAME_TIMER();
    e_nextVoice = t0 + VOICE_INTERVAL;
    e_nextRepair = t0 + REPAIR_INTERVAL;
    return true;
}


void TeleportEscortBehind(Entity ref, float spd) {
    Vector3 pos = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(ref, 0.0f, -SPAWN_OFFSET, 0.0f);
    float hd = ENTITY::GET_ENTITY_HEADING(ref);
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(e_veh, pos.x, pos.y, pos.z, false, false, false);
    ENTITY::SET_ENTITY_HEADING(e_veh, hd);
    VEHICLE::SET_VEHICLE_ON_GROUND_PROPERLY(e_veh);
    if (spd > 0.0f) VEHICLE::SET_VEHICLE_FORWARD_SPEED(e_veh, spd);
    e_taskRefreshAt = 0; e_stuckSince = 0; e_flipSince = 0;
}

void TickEscort(Ped pped, int t) {
    if (e_blip != 0 && t >= e_blipNext) {
        e_blipRed = !e_blipRed;
        UI::SET_BLIP_COLOUR(e_blip, e_blipRed ? 1 : 3);
        e_blipNext = t + 400;
    }

    if (ENTITY::IS_ENTITY_DEAD(pped) || CAM::IS_SCREEN_FADED_OUT()) {
        if (e_mode != 0) EscortCleanup();
        e_retryAt = t + 3000;
        return;
    }

    Hash hVeh = GAMEPLAY::GET_HASH_KEY(CRUISER_MODEL);
    Hash hCop = GAMEPLAY::GET_HASH_KEY(COP_MODEL);

    if (e_mode == 0) {
        if (t >= e_retryAt) { e_mode = 1; e_loadDeadline = t + 6000; }
        return;
    }
    if (e_mode == 1) {
        STREAMING::REQUEST_MODEL(hVeh);
        STREAMING::REQUEST_MODEL(hCop);
        if (STREAMING::HAS_MODEL_LOADED(hVeh) && STREAMING::HAS_MODEL_LOADED(hCop)) {
            if (SpawnEscort(pped)) { e_mode = 2; Notify("~g~Police escort active"); }
            else { e_mode = 0; e_retryAt = t + 4000; }
        } else if (t > e_loadDeadline) {
            e_mode = 0; e_retryAt = t + 5000;
        }
        return;
    }

    if (!ENTITY::DOES_ENTITY_EXIST(e_veh) || !ENTITY::DOES_ENTITY_EXIST(e_driver) || !ENTITY::DOES_ENTITY_EXIST(e_pass)
        || ENTITY::IS_ENTITY_DEAD(e_driver) || ENTITY::IS_ENTITY_DEAD(e_pass)) {
        EscortCleanup(); e_retryAt = t + 2000; return;
    }

    Vehicle pveh = PED::GET_VEHICLE_PED_IS_IN(pped, false);
    bool inVeh = ENTITY::DOES_ENTITY_EXIST(pveh) && pveh != e_veh;
    float pspeed = inVeh ? ENTITY::GET_ENTITY_SPEED(pveh) : 0.0f;
    if (pspeed >= 3.0f) e_lastMoving = t;

    if (inVeh && t >= e_hornCooldown && (t - e_lastMoving) <= 1000 && ENTITY::HAS_ENTITY_COLLIDED_WITH_ANYTHING(pveh)) {
        Vector3 front = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(pveh, 0.0f, 4.5f, 0.0f);
        Vehicle hitV = VEHICLE::GET_CLOSEST_VEHICLE(front.x, front.y, front.z, 3.8f, 0, 70);
        if (ENTITY::DOES_ENTITY_EXIST(hitV) && hitV != pveh && hitV != e_veh) {
            e_hornUntil = t + 5000;
            e_hornCooldown = t + 13000;
        }
    }
    if (t < e_hornUntil) {
        VEHICLE::START_VEHICLE_HORN(e_veh, 400, GAMEPLAY::GET_HASH_KEY("HELDDOWN"), false);
    }

    if (t < e_nextThink) return;
    e_nextThink = t + 150;

    if (t >= e_nextRepair) {
        e_nextRepair = t + REPAIR_INTERVAL;
        VEHICLE::SET_VEHICLE_FIXED(e_veh);
        VEHICLE::SET_VEHICLE_DEFORMATION_FIXED(e_veh);
        VEHICLE::SET_VEHICLE_DIRT_LEVEL(e_veh, 0.0f);
    }

    if (t >= e_nextVoice) {
        e_nextVoice = t + VOICE_INTERVAL;
        Ped speaker = (GAMEPLAY::GET_RANDOM_INT_IN_RANGE(0, 2) == 0) ? e_driver : e_pass;
        if (!AUDIO::IS_AMBIENT_SPEECH_PLAYING(speaker)) {
            char* lines[5] = { "GENERIC_HI", "GENERIC_THANKS", "CHAT_STATE", "CHAT_RESP", "COP_ARRIVAL_ANNOUNCE" };
            AUDIO::_PLAY_AMBIENT_SPEECH1(speaker, lines[GAMEPLAY::GET_RANDOM_INT_IN_RANGE(0, 5)], "SPEECH_PARAMS_FORCE_NORMAL_CLEAR");
        }
    }

    WEAPON::SET_FLASH_LIGHT_ACTIVE_HISTORY(e_driver, true);
    WEAPON::SET_FLASH_LIGHT_ACTIVE_HISTORY(e_pass, true);

    if (t >= e_nextScan) {
        e_nextScan = t + 500;
        Ped tp = ScanRedBlipThreat(pped, e_driver, e_pass);
        if (tp != 0) { e_threatPed = tp; e_lastCombat = t; }
        else e_threatPed = 0;
    }
    if (ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ANY_PED(pped) || ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ANY_PED(e_driver) || ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ANY_PED(e_pass)) {
        e_lastCombat = t;
        ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(pped);
        ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(e_driver);
        ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(e_pass);
    }

    bool combatNow = (e_lastCombat > 0) && ((t - e_lastCombat) < COMBAT_COOLDOWN);
    bool canDismount = (!inVeh) || (pspeed < 4.0f);

    if ((e_mode == 2 || e_mode == 4) && combatNow && canDismount) { e_mode = 3; e_leaveIssued = false; }
    else if (e_mode == 3 && (!combatNow || (inVeh && pspeed >= 4.0f))) { e_mode = 4; e_returnIssued = false; }

    if (e_mode == 2) {
        if (!PED::IS_PED_IN_VEHICLE(e_driver, e_veh, false) || !PED::IS_PED_IN_VEHICLE(e_pass, e_veh, false)) {
            e_mode = 4; e_returnIssued = false; return;
        }
        if (!inVeh) {
            if (!e_held) { VEHICLE::SET_VEHICLE_SIREN(e_veh, false); e_siren = false; e_held = true; }
            AI::TASK_VEHICLE_TEMP_ACTION(e_driver, e_veh, 1, 2000);
            if (DistEnt(pped, e_veh) > TELEPORT_DIST * 3.0f) TeleportEscortBehind(pped, 0.0f);
            return;
        }
        if (e_held) {
            VEHICLE::SET_VEHICLE_HANDBRAKE(e_veh, false);
            VEHICLE::SET_VEHICLE_ENGINE_ON(e_veh, true, true, false);
            AI::CLEAR_PED_TASKS(e_driver);
            e_held = false; e_taskRefreshAt = 0;
        }

        float dist = DistEnt(pveh, e_veh);
        float vspeed = ENTITY::GET_ENTITY_SPEED(e_veh);
        float limit = (pspeed > 15.0f) ? TELEPORT_DIST_FAST : TELEPORT_DIST;
        if (dist > limit) { TeleportEscortBehind(pveh, pspeed); return; }

        if (pspeed > 6.0f && vspeed < 0.8f && dist > 12.0f) {
            if (e_stuckSince == 0) e_stuckSince = t;
            else if (t - e_stuckSince > 4000) { TeleportEscortBehind(pveh, pspeed); return; }
        } else e_stuckSince = 0;

        if (!VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(e_veh) || ENTITY::IS_ENTITY_IN_WATER(e_veh)) {
            if (e_flipSince == 0) e_flipSince = t;
            else if (t - e_flipSince > 4000) { TeleportEscortBehind(pveh, pspeed); return; }
        } else e_flipSince = 0;

        if (t >= e_brakeUntil && t >= e_obstacleCool) {
            Vector3 ahead = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(e_veh, 0.0f, 8.0f, 0.0f);
            Vehicle obs = VEHICLE::GET_CLOSEST_VEHICLE(ahead.x, ahead.y, ahead.z, 4.0f, 0, 70);
            if (ENTITY::DOES_ENTITY_EXIST(obs) && obs != e_veh && obs != pveh) {
                AI::TASK_VEHICLE_TEMP_ACTION(e_driver, e_veh, 1, 700);
                e_brakeUntil = t + 750; e_obstacleCool = t + 3500; e_taskRefreshAt = 0;
            }
        }

        if (t >= e_brakeUntil && t >= e_taskRefreshAt) {
            int style = (pspeed > 18.0f) ? 1074528293 : 786603;
            float spd = pspeed * 1.5f + 12.0f;
            if (spd < 15.0f) spd = 15.0f;
            if (spd > 90.0f) spd = 90.0f;
            AI::TASK_VEHICLE_ESCORT(e_driver, e_veh, pveh, -1, spd, style, FOLLOW_GAP, 0, 5.0f);
            e_taskRefreshAt = t + 5000;
        }

        if (e_threatPed != 0 && ENTITY::DOES_ENTITY_EXIST(e_threatPed) && !ENTITY::IS_ENTITY_DEAD(e_threatPed) && DistEnt(e_veh, e_threatPed) < 50.0f) {
            if (t >= e_nextShoot) {
                AI::TASK_VEHICLE_SHOOT_AT_PED(e_pass, e_threatPed, 20.0f);
                e_nextShoot = t + 2500; e_shooting = true;
            }
        } else if (e_shooting) {
            AI::CLEAR_PED_TASKS(e_pass);
            e_shooting = false;
        }

        bool wantSiren = false;
        if (VEHICLE::IS_VEHICLE_SIREN_ON(pveh)) wantSiren = true;
        else if (VEHICLE::GET_VEHICLE_CLASS(pveh) != 18 && (pspeed * 2.23694f) > 3.0f) wantSiren = true;
        if (wantSiren != e_siren) {
            e_siren = wantSiren;
            VEHICLE::SET_VEHICLE_HAS_MUTED_SIRENS(e_veh, false);
            VEHICLE::SET_VEHICLE_SIREN(e_veh, wantSiren);
        }
    } else if (e_mode == 3) {
        if (!e_leaveIssued) {
            AI::TASK_VEHICLE_TEMP_ACTION(e_driver, e_veh, 1, 3000);
            e_held = true; VEHICLE::SET_VEHICLE_SIREN(e_veh, false); e_siren = false;
            AI::TASK_LEAVE_VEHICLE(e_driver, e_veh, 0);
            AI::TASK_LEAVE_VEHICLE(e_pass, e_veh, 0);
            e_leaveIssued = true; e_nextCombatTask = t + 2500;
            return;
        }
        if (t >= e_nextCombatTask) {
            if (!PED::IS_PED_IN_VEHICLE(e_driver, e_veh, false)) {
                if (e_threatPed != 0 && ENTITY::DOES_ENTITY_EXIST(e_threatPed)) AI::TASK_COMBAT_PED(e_driver, e_threatPed, 0, 16);
                else AI::TASK_COMBAT_HATED_TARGETS_AROUND_PED(e_driver, 70.0f, 0);
            }
            if (!PED::IS_PED_IN_VEHICLE(e_pass, e_veh, false)) {
                if (e_threatPed != 0 && ENTITY::DOES_ENTITY_EXIST(e_threatPed)) AI::TASK_COMBAT_PED(e_pass, e_threatPed, 0, 16);
                else AI::TASK_COMBAT_HATED_TARGETS_AROUND_PED(e_pass, 70.0f, 0);
            }
            e_nextCombatTask = t + 3000;
        }
    } else if (e_mode == 4) {
        if (!e_returnIssued) {
            AI::TASK_ENTER_VEHICLE(e_driver, e_veh, 10000, -1, 2.0f, 1, 0);
            AI::TASK_ENTER_VEHICLE(e_pass, e_veh, 10000, 0, 2.0f, 1, 0);
            e_returnIssued = true; e_returnAt = t;
            return;
        }
        if (PED::IS_PED_IN_VEHICLE(e_driver, e_veh, false) && PED::IS_PED_IN_VEHICLE(e_pass, e_veh, false)) {
            e_mode = 2; e_taskRefreshAt = 0; e_leaveIssued = false;
        } else if (t - e_returnAt > 12000) {
            PED::SET_PED_INTO_VEHICLE(e_driver, e_veh, -1);
            PED::SET_PED_INTO_VEHICLE(e_pass, e_veh, 0);
        }
    }
}


void DropTrafficStop(int i, bool resume) {
    if (!ts_stops[i].active) return;
    Ped d = ts_stops[i].driver;
    Vehicle v = ts_stops[i].veh;
    if (ENTITY::DOES_ENTITY_EXIST(d) && !ENTITY::IS_ENTITY_DEAD(d)) {
        AUDIO::STOP_CURRENT_PLAYING_AMBIENT_SPEECH(d);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(d, false);
        PED::SET_PED_KEEP_TASK(d, false);
        AI::CLEAR_PED_TASKS(d);
        if (resume && ENTITY::DOES_ENTITY_EXIST(v) && PED::IS_PED_IN_VEHICLE(d, v, false)) {
            VEHICLE::SET_VEHICLE_ENGINE_ON(v, true, true, false);
        }
        ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&d);
    }
    if (ENTITY::DOES_ENTITY_EXIST(v)) ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&v);
    ts_stops[i].active = false;
}

bool IsDriverAimedAt(Ped pped, Ped target) {
    Player pid = PLAYER::PLAYER_ID();
    return PLAYER::IS_PLAYER_FREE_AIMING_AT_ENTITY(pid, target) || PLAYER::IS_PLAYER_TARGETTING_ENTITY(pid, target);
}

void TryStartTrafficStop(Ped pped, Vehicle pveh, int t) {
    if (WEAPON::IS_PED_ARMED(pped, 7)) return;
    int slot = -1;
    for (int i = 0; i < 4; i++) { if (!ts_stops[i].active) { slot = i; break; } }
    if (slot == -1) return;

    float samples[5] = { 8.0f, 14.0f, 20.0f, 28.0f, 36.0f };
    Vehicle targetVeh = 0;
    Ped targetDrv = 0;
    for (int s = 0; s < 5; s++) {
        Vector3 pt = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(pveh, 0.0f, samples[s], 0.0f);
        Vehicle v = VEHICLE::GET_CLOSEST_VEHICLE(pt.x, pt.y, pt.z, 3.5f, 0, 70);
        if (ENTITY::DOES_ENTITY_EXIST(v) && v != pveh && v != e_veh && VEHICLE::IS_VEHICLE_DRIVEABLE(v, false)) {
            int cls = VEHICLE::GET_VEHICLE_CLASS(v);
            if (cls != 13 && cls != 14 && cls != 15 && cls != 16 && cls != 21) {
                Ped d = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, -1);
                if (ENTITY::DOES_ENTITY_EXIST(d) && !ENTITY::IS_ENTITY_DEAD(d) && !PED::IS_PED_A_PLAYER(d)
                    && d != e_driver && d != e_pass && d != bg_guards[0].ped && d != bg_guards[1].ped) {
                    targetVeh = v; targetDrv = d; break;
                }
            }
        }
    }

    if (targetVeh != 0) {
        ts_stops[slot].active = true;
        ts_stops[slot].veh = targetVeh;
        ts_stops[slot].driver = targetDrv;
        ts_stops[slot].stage = 1;
        ts_stops[slot].t0 = t;
        ts_stops[slot].nextBrake = 0;

        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(targetVeh, true, true);
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(targetDrv, true, true);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(targetDrv, true);
        PED::SET_PED_FLEE_ATTRIBUTES(targetDrv, 0, false);
        PED::SET_PED_COMBAT_ATTRIBUTES(targetDrv, 17, false);
        PED::SET_PED_KEEP_TASK(targetDrv, true);
        VEHICLE::_BRING_VEHICLE_TO_HALT(targetVeh, 6.0f, 2, false);
        Notify("~b~Traffic stop");
    } else {
        Notify("~y~Traffic stop: no car ahead");
    }
}

void TickTrafficStop(Ped pped, int t) {
    bool l1 = CONTROLS::IS_DISABLED_CONTROL_PRESSED(0, 37) || CONTROLS::IS_DISABLED_CONTROL_PRESSED(0, 85);
    bool r1 = CONTROLS::IS_DISABLED_CONTROL_PRESSED(0, 44) || CONTROLS::IS_DISABLED_CONTROL_PRESSED(0, 76);
    bool held = l1 && r1;

    if (held) {
        CONTROLS::DISABLE_CONTROL_ACTION(0, 85, true);
        CONTROLS::DISABLE_CONTROL_ACTION(0, 76, true);
        CONTROLS::DISABLE_CONTROL_ACTION(0, 37, true);
        CONTROLS::DISABLE_CONTROL_ACTION(0, 44, true);
        if (!ts_comboHeld && (t - ts_lastFire) >= 3000) {
            ts_lastFire = t;
            Vehicle pveh = PED::GET_VEHICLE_PED_IS_IN(pped, false);
            if (ENTITY::DOES_ENTITY_EXIST(pveh)) TryStartTrafficStop(pped, pveh, t);
        }
    }
    ts_comboHeld = held;

    if (t < ts_nextThink) return;
    ts_nextThink = t + 100;

    for (int i = 0; i < 4; i++) {
        if (!ts_stops[i].active) continue;
        Ped d = ts_stops[i].driver;
        Vehicle v = ts_stops[i].veh;
        if (!ENTITY::DOES_ENTITY_EXIST(d) || ENTITY::IS_ENTITY_DEAD(d) || !ENTITY::DOES_ENTITY_EXIST(v) || ENTITY::IS_ENTITY_DEAD(v)) {
            DropTrafficStop(i, false); continue;
        }
        bool inside = PED::IS_PED_IN_VEHICLE(d, v, false);
        int st = ts_stops[i].stage;

        if (st == 1) {
            if (t >= ts_stops[i].nextBrake) { AI::TASK_VEHICLE_TEMP_ACTION(d, v, 1, 2500); ts_stops[i].nextBrake = t + 1500; }
            if (ENTITY::GET_ENTITY_SPEED(v) < 0.6f || (t - ts_stops[i].t0) > 10000) { ts_stops[i].stage = 2; ts_stops[i].t0 = t; }
        } else if (st == 2) {
            if (t >= ts_stops[i].nextBrake) { AI::TASK_VEHICLE_TEMP_ACTION(d, v, 1, 2500); ts_stops[i].nextBrake = t + 1500; }
            if ((t - ts_stops[i].t0) >= 3000) { AI::TASK_LEAVE_VEHICLE(d, v, 0); ts_stops[i].stage = 3; ts_stops[i].t0 = t; }
        } else if (st == 3) {
            if (!inside) {
                ts_stops[i].spot = ENTITY::GET_ENTITY_COORDS(d, true);
                ts_stops[i].stage = 4; ts_stops[i].t0 = t;
                ts_stops[i].talkEnd = t + 20000; ts_stops[i].nextLine = t + 600; ts_stops[i].nextStill = t + 1300;
                AI::TASK_TURN_PED_TO_FACE_ENTITY(d, pped, 1200);
            } else if ((t - ts_stops[i].t0) > 8000) {
                AI::TASK_LEAVE_VEHICLE(d, v, 16); ts_stops[i].t0 = t;
            }
        } else if (st == 4) {
            if (IsDriverAimedAt(pped, d)) {
                AUDIO::STOP_CURRENT_PLAYING_AMBIENT_SPEECH(d);
                AI::CLEAR_PED_TASKS(d);
                AI::TASK_HANDS_UP(d, -1, pped, -1, 0);
                ts_stops[i].stage = 5; ts_stops[i].aimLast = t; ts_stops[i].nextHands = t + 8000; continue;
            }
            if (t >= ts_stops[i].nextStill) { AI::TASK_STAND_STILL(d, 2500); ts_stops[i].nextStill = t + 2000; }
            if (t >= ts_stops[i].talkEnd) {
                AUDIO::STOP_CURRENT_PLAYING_AMBIENT_SPEECH(d);
                AI::CLEAR_PED_TASKS(d);
                PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(d, false);
                PED::SET_PED_KEEP_TASK(d, false);
                AI::TASK_ENTER_VEHICLE(d, v, 15000, -1, 1.0f, 1, 0);
                ts_stops[i].stage = 7; ts_stops[i].t0 = t; continue;
            }
            if (t >= ts_stops[i].nextLine && !AUDIO::IS_AMBIENT_SPEECH_PLAYING(d)) {
                char* lines[6] = { "GENERIC_HI", "GENERIC_HOWS_IT_GOING", "GENERIC_WHATEVER", "CHAT_STATE", "CHAT_RESP", "GENERIC_SHOCKED_MED" };
                AUDIO::_PLAY_AMBIENT_SPEECH1(d, lines[GAMEPLAY::GET_RANDOM_INT_IN_RANGE(0, 6)], "SPEECH_PARAMS_FORCE_NORMAL_CLEAR");
                ts_stops[i].nextLine = t + 2000;
            }
        } else if (st == 5) {
            if (IsDriverAimedAt(pped, d)) {
                ts_stops[i].aimLast = t;
                if (t >= ts_stops[i].nextHands) { AI::TASK_HANDS_UP(d, -1, pped, -1, 0); ts_stops[i].nextHands = t + 8000; }
            } else if ((t - ts_stops[i].aimLast) > 3000) {
                AI::CLEAR_PED_TASKS(d);
                ts_stops[i].stage = 6; ts_stops[i].holdEnd = t + 30000; ts_stops[i].nextStill = 0;
            }
        } else if (st == 6) {
            if (IsDriverAimedAt(pped, d)) {
                AI::CLEAR_PED_TASKS(d); AI::TASK_HANDS_UP(d, -1, pped, -1, 0);
                ts_stops[i].stage = 5; ts_stops[i].aimLast = t; ts_stops[i].nextHands = t + 8000; continue;
            }
            if (t >= ts_stops[i].nextStill) { AI::TASK_STAND_STILL(d, 2500); ts_stops[i].nextStill = t + 2000; }
            if (t >= ts_stops[i].holdEnd) {
                PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(d, false);
                PED::SET_PED_KEEP_TASK(d, false);
                AI::TASK_ENTER_VEHICLE(d, v, 15000, -1, 1.0f, 1, 0);
                ts_stops[i].stage = 7; ts_stops[i].t0 = t;
            }
        } else if (st == 7) {
            if (inside) { ts_stops[i].active = false; continue; }
            if ((t - ts_stops[i].t0) > 15000) DropTrafficStop(i, false);
        }
    }
}


void SetupBodyguard(Ped p) {
    Hash playerGrp = GAMEPLAY::GET_HASH_KEY("PLAYER");
    Hash rifle = GAMEPLAY::GET_HASH_KEY("WEAPON_CARBINERIFLE");
    Hash pistol = GAMEPLAY::GET_HASH_KEY("WEAPON_APPISTOL");

    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(p, true, true);
    ENTITY::SET_ENTITY_INVINCIBLE(p, true);
    ENTITY::SET_ENTITY_PROOFS(p, true, true, true, true, true, true, true, true);
    PED::SET_PED_DIES_WHEN_INJURED(p, false);
    PED::SET_PED_CAN_RAGDOLL(p, false);
    PED::SET_PED_SUFFERS_CRITICAL_HITS(p, false);
    PED::SET_PED_CAN_BE_DRAGGED_OUT(p, false);
    PED::SET_PED_CONFIG_FLAG(p, 32, false);
    PED::SET_PED_CAN_BE_TARGETTED(p, false);
    PED::SET_PED_RELATIONSHIP_GROUP_HASH(p, playerGrp);
    PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, true);
    PED::SET_PED_FLEE_ATTRIBUTES(p, 0, false);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 0, true);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 1, false);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 2, true);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 3, false);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 5, true);
    PED::SET_PED_COMBAT_ATTRIBUTES(p, 46, true);
    PED::SET_PED_COMBAT_MOVEMENT(p, 1);
    PED::SET_PED_COMBAT_ABILITY(p, 2);
    PED::SET_PED_ACCURACY(p, 70);
    PED::SET_PED_KEEP_TASK(p, true);
    RandomizeCopLook(p);

    WEAPON::GIVE_WEAPON_TO_PED(p, rifle, 9999, false, true);
    WEAPON::GIVE_WEAPON_COMPONENT_TO_PED(p, rifle, GAMEPLAY::GET_HASH_KEY("COMPONENT_AT_AR_FLSH"));
    WEAPON::SET_PED_INFINITE_AMMO(p, true, rifle);

    WEAPON::GIVE_WEAPON_TO_PED(p, pistol, 9999, false, false);
    WEAPON::GIVE_WEAPON_COMPONENT_TO_PED(p, pistol, GAMEPLAY::GET_HASH_KEY("COMPONENT_AT_PI_FLSH"));
    WEAPON::SET_PED_INFINITE_AMMO(p, true, pistol);

    PED::SET_PED_CAN_SWITCH_WEAPON(p, false);
    WEAPON::SET_CURRENT_PED_WEAPON(p, rifle, true);
}

void TickBodyguards(Ped pped, int t) {
    if (ENTITY::IS_ENTITY_DEAD(pped) || CAM::IS_SCREEN_FADED_OUT()) {
        for (int i = 0; i < 2; i++) {
            if (ENTITY::DOES_ENTITY_EXIST(bg_guards[i].ped)) {
                AI::CLEAR_PED_TASKS_IMMEDIATELY(bg_guards[i].ped);
                ENTITY::DELETE_ENTITY(&bg_guards[i].ped);
                bg_guards[i].ped = 0;
            }
        }
        bg_retryAt = t + 3000;
        return;
    }

    Hash hCop = GAMEPLAY::GET_HASH_KEY(COP_MODEL);
    float offX[2] = { -1.3f, 1.3f };
    float offY[2] = { -2.6f, -2.6f };

    for (int i = 0; i < 2; i++) {
        if (bg_guards[i].ped != 0 && (!ENTITY::DOES_ENTITY_EXIST(bg_guards[i].ped) || ENTITY::IS_ENTITY_DEAD(bg_guards[i].ped))) {
            ENTITY::DELETE_ENTITY(&bg_guards[i].ped);
            bg_guards[i].ped = 0;
        }
        if (bg_guards[i].ped == 0 && t >= bg_retryAt) {
            STREAMING::REQUEST_MODEL(hCop);
            if (STREAMING::HAS_MODEL_LOADED(hCop)) {
                Vector3 pos = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(pped, offX[i], offY[i], 0.0f);
                Ped p = PED::CREATE_PED(4, hCop, pos.x, pos.y, pos.z, ENTITY::GET_ENTITY_HEADING(pped), false, false);
                if (ENTITY::DOES_ENTITY_EXIST(p)) {
                    SetupBodyguard(p);
                    bg_guards[i].ped = p;
                    bg_guards[i].nextVoice = t + 2500 * (i + 1);
                    bg_guards[i].modeApplied = -1;
                }
            }
        }
    }

    if (t < bg_nextThink) return;
    bg_nextThink = t + 150;

    Vehicle rawPV = PED::IS_PED_IN_ANY_VEHICLE(pped, false) ? PED::GET_VEHICLE_PED_IS_IN(pped, false) : 0;
    if (rawPV != bg_pvCandidate) { bg_pvCandidate = rawPV; bg_pvSince = t; }
    else if ((t - bg_pvSince) >= 500) { bg_pvConfirmed = rawPV; }
    Vehicle pv = ENTITY::DOES_ENTITY_EXIST(bg_pvConfirmed) ? bg_pvConfirmed : 0;

    Vector3 pc = ENTITY::GET_ENTITY_COORDS(pped, true);
    if (PED::IS_PED_SHOOTING(pped) || GAMEPLAY::IS_ANY_PED_SHOOTING_IN_AREA(pc.x - 45.0f, pc.y - 45.0f, pc.z - 45.0f, pc.x + 45.0f, pc.y + 45.0f, pc.z + 45.0f, false, true)) {
        bg_lastGun = t;
    }
    if (PED::IS_PED_IN_MELEE_COMBAT(pped)) bg_lastMelee = t;
    if (bg_lastGun > 0 && (t - bg_lastGun) < 6000) bg_mode = 2;
    else if (bg_lastMelee > 0 && (t - bg_lastMelee) < 2500) bg_mode = 1;
    else bg_mode = 0;

    if (t >= bg_nextScan) {
        bg_nextScan = t + 500;
        bg_threat = (bg_mode == 2) ? ScanRedBlipThreat(pped, bg_guards[0].ped, bg_guards[1].ped) : 0;
    }

    Hash rifle = GAMEPLAY::GET_HASH_KEY("WEAPON_CARBINERIFLE");
    Hash pistol = GAMEPLAY::GET_HASH_KEY("WEAPON_APPISTOL");

    for (int i = 0; i < 2; i++) {
        Ped g = bg_guards[i].ped;
        if (g == 0) continue;
        bg_guards[i].inCar = PED::IS_PED_IN_ANY_VEHICLE(g, false);

        float lim = (pv != 0) ? 70.0f : 45.0f;
        if (t >= bg_guards[i].nextTP && DistEnt(pped, g) > lim) {
            bg_guards[i].nextTP = t + 3000;
            if (pv != 0 && VEHICLE::IS_VEHICLE_SEAT_FREE(pv, i)) {
                PED::SET_PED_INTO_VEHICLE(g, pv, i);
            } else {
                Vector3 tp = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(pped, offX[i], offY[i], 0.0f);
                AI::CLEAR_PED_TASKS_IMMEDIATELY(g);
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(g, tp.x, tp.y, tp.z, false, false, false);
            }
        }


        if (t >= bg_guards[i].nextWeapon) {
            bg_guards[i].nextWeapon = t + 700;
            Hash want = bg_guards[i].inCar ? pistol : rifle;
            if (WEAPON::GET_SELECTED_PED_WEAPON(g) != want) WEAPON::SET_CURRENT_PED_WEAPON(g, want, true);
            WEAPON::SET_FLASH_LIGHT_ACTIVE_HISTORY(g, true);
        }

        Vehicle gv = PED::GET_VEHICLE_PED_IS_IN(g, false);
        if (pv != 0) {
            if (bg_guards[i].inCar && gv == pv) {
                if (bg_mode == 2 && bg_threat != 0 && ENTITY::DOES_ENTITY_EXIST(bg_threat)) {
                    if (t >= bg_guards[i].nextShoot) { AI::TASK_VEHICLE_SHOOT_AT_PED(g, bg_threat, 20.0f); bg_guards[i].nextShoot = t + 2500; bg_guards[i].shooting = true; }
                } else if (bg_guards[i].shooting) { AI::CLEAR_PED_TASKS(g); bg_guards[i].shooting = false; }
            } else {
                float spd = ENTITY::GET_ENTITY_SPEED(pv);
                if (bg_guards[i].enterVeh != pv) {
                    int seat = VEHICLE::IS_VEHICLE_SEAT_FREE(pv, 0) ? 0 : (VEHICLE::IS_VEHICLE_SEAT_FREE(pv, 1) ? 1 : -1);
                    if (seat != -1) {
                        AI::TASK_ENTER_VEHICLE(g, pv, 15000, seat, 3.0f, 1, 0);
                        bg_guards[i].enterVeh = pv; bg_guards[i].seatWant = seat; bg_guards[i].enterAt = t;
                    }
                } else if ((t - bg_guards[i].enterAt) > 12000 || (spd > 6.0f && (t - bg_guards[i].enterAt) > 2500)) {
                    PED::SET_PED_INTO_VEHICLE(g, pv, bg_guards[i].seatWant);
                    bg_guards[i].enterAt = t;
                }
            }
        } else {
            bg_guards[i].enterVeh = 0;
            if (bg_guards[i].inCar && ENTITY::DOES_ENTITY_EXIST(gv) && t >= bg_guards[i].nextLeave) {
                float spd = ENTITY::GET_ENTITY_SPEED(gv);
                AI::TASK_LEAVE_VEHICLE(g, gv, (spd > 8.0f) ? 4160 : 0);
                bg_guards[i].nextLeave = t + 1800; bg_guards[i].nextTask = 0;
            }
        }

        if (!bg_guards[i].inCar && pv == 0) {
            if (bg_guards[i].modeApplied != bg_mode) {
                bg_guards[i].modeApplied = bg_mode;
                PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(g, bg_mode != 2);
                AI::CLEAR_PED_TASKS(g);
                bg_guards[i].nextTask = 0;
            }
            if (bg_mode == 0 && t >= bg_guards[i].nextTask) {
                float ratio = AI::IS_PED_SPRINTING(pped) ? 3.0f : (AI::IS_PED_RUNNING(pped) ? 2.0f : 1.0f);
                AI::TASK_FOLLOW_TO_OFFSET_OF_ENTITY(g, pped, offX[i], offY[i], 0.0f, ratio, -1, 1.0f, true);
                bg_guards[i].nextTask = t + 3000;
            } else if (bg_mode == 1 && t >= bg_guards[i].nextTask) {
                AI::TASK_STAND_STILL(g, 1500);
                bg_guards[i].nextTask = t + 1000;
            } else if (bg_mode == 2 && t >= bg_guards[i].nextTask) {
                if (bg_threat != 0 && ENTITY::DOES_ENTITY_EXIST(bg_threat)) AI::TASK_COMBAT_PED(g, bg_threat, 0, 16);
                else AI::TASK_COMBAT_HATED_TARGETS_AROUND_PED(g, 60.0f, 0);
                bg_guards[i].nextTask = t + 3000;
            }
        }

        if (t >= bg_guards[i].nextVoice) {
            bg_guards[i].nextVoice = t + 5000;
            if (!AUDIO::IS_AMBIENT_SPEECH_PLAYING(g)) {
                char* vLines[5] = { "GENERIC_HI", "GENERIC_HOWS_IT_GOING", "CHAT_STATE", "PROVOKE_GENERIC", "COP_ARRIVAL_ANNOUNCE" };
                AUDIO::_PLAY_AMBIENT_SPEECH1(g, vLines[GAMEPLAY::GET_RANDOM_INT_IN_RANGE(0, 5)], "SPEECH_PARAMS_FORCE_SHOUTED_CLEAR");
            }
        }
    }
}

void TickLivingCityAndRepair(Ped pped, int t) {
    if (ENTITY::IS_ENTITY_DEAD(pped)) return;

    PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(1.15f);
    PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(1.10f, 1.10f);

    if (t >= pr_nextRepair) {
        pr_nextRepair = t + 10000;
        Vehicle v = PED::GET_VEHICLE_PED_IS_IN(pped, false);
        if (ENTITY::DOES_ENTITY_EXIST(v) && VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, -1) == pped) {
            VEHICLE::SET_VEHICLE_FIXED(v);
            VEHICLE::SET_VEHICLE_DEFORMATION_FIXED(v);
            VEHICLE::SET_VEHICLE_ENGINE_HEALTH(v, 1000.0f);
            VEHICLE::SET_VEHICLE_PETROL_TANK_HEALTH(v, 1000.0f);
            VEHICLE::SET_VEHICLE_BODY_HEALTH(v, 1000.0f);
        }
    }

    Vector3 pc = ENTITY::GET_ENTITY_COORDS(pped, true);
    if (t >= lc_nextScan) {
        lc_nextScan = t + 2000;
        for (int i = 0; i < 8; i++) {
            if (!ENTITY::DOES_ENTITY_EXIST(lc_vehs[i]) || DistEnt(lc_vehs[i], pped) > 85.0f) {
                float sx = pc.x + GAMEPLAY::GET_RANDOM_FLOAT_IN_RANGE(-45.0f, 45.0f);
                float sy = pc.y + GAMEPLAY::GET_RANDOM_FLOAT_IN_RANGE(-45.0f, 45.0f);
                Vehicle rv = VEHICLE::GET_RANDOM_VEHICLE_IN_SPHERE(sx, sy, pc.z, 40.0f, 0, 0);
                if (ENTITY::DOES_ENTITY_EXIST(rv) && rv != e_veh) {
                    lc_vehs[i] = rv;
                    lc_horns[i] = t + GAMEPLAY::GET_RANDOM_INT_IN_RANGE(3000, 12000);
                }
            }
        }
    }
    for (int i = 0; i < 8; i++) {
        if (ENTITY::DOES_ENTITY_EXIST(lc_vehs[i]) && t >= lc_horns[i]) {
            VEHICLE::START_VEHICLE_HORN(lc_vehs[i], GAMEPLAY::GET_RANDOM_INT_IN_RANGE(450, 1400), 0, false);
            lc_horns[i] = t + GAMEPLAY::GET_RANDOM_INT_IN_RANGE(6000, 16000);
        }
    }

    if (t >= lc_nextArg) {
        lc_nextArg = t + 28000;
        Ped a = 0, b = 0;
        if (PED::GET_CLOSEST_PED(pc.x + 12.0f, pc.y + 12.0f, pc.z, 15.0f, 1, 0, &a, 0, 1, -1) &&
            PED::GET_CLOSEST_PED(pc.x - 12.0f, pc.y - 12.0f, pc.z, 15.0f, 1, 0, &b, 0, 1, -1)) {
            if (ENTITY::DOES_ENTITY_EXIST(a) && ENTITY::DOES_ENTITY_EXIST(b) && a != b && !PED::IS_PED_A_PLAYER(a) && !PED::IS_PED_A_PLAYER(b)) {
                AI::TASK_TURN_PED_TO_FACE_ENTITY(a, b, 2500);
                AI::TASK_TURN_PED_TO_FACE_ENTITY(b, a, 2500);
                if (GAMEPLAY::GET_RANDOM_INT_IN_RANGE(0, 100) < 28) AI::TASK_COMBAT_PED(a, b, 0, 16);
                else AI::TASK_CHAT_TO_PED(a, b, 0, pc.x, pc.y, pc.z, 0.0f, 9000.0f);
            }
        }
    }
}

void main() {
    int t0 = GAMEPLAY::GET_GAME_TIMER();
    e_retryAt = t0 + 1500;
    bg_retryAt = t0 + 1500;
    pr_nextRepair = t0 + 10000;
    Notify("~g~Unified Police + Bodyguards + Traffic Stop + Living City Loaded!");

    while (true) {
        SYSTEM::WAIT(0);
        int t = GAMEPLAY::GET_GAME_TIMER();
        Ped pped = PLAYER::PLAYER_PED_ID();
        if (!ENTITY::DOES_ENTITY_EXIST(pped)) continue;

        TickEscort(pped, t);
        TickTrafficStop(pped, t);
        TickBodyguards(pped, t);
        TickLivingCityAndRepair(pped, t);
    }
}

