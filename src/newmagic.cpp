#include <stdlib.h>
#include <time.h>

#include "structs.hpp"
#include "awake.hpp"
#include "db.hpp"
#include "comm.hpp"
#include "interpreter.hpp"
#include "handler.hpp"
#include "dg_scripts.hpp"
#include "newmagic.hpp"
#include "utils.hpp"
#include "screen.hpp"
#include "constants.hpp"
#include "olc.hpp"
#include "config.hpp"
#include "ignore_system.hpp"
#include "invis_resistance_tests.hpp"
#include "newdb.hpp"
#include "playerdoc.hpp"
#include "newhouse.hpp"
#include "quest.hpp"
#include "ritualcast.hpp"
#include "gmcp.hpp"

#define POWER(name) void (name)(struct char_data *ch, struct char_data *spirit, struct spirit_data *spiritdata, char *arg)
#define FAILED_CAST "You fail to bind the mana to your will.\r\n"
#define CH_IN_SUNLIGHT(ch) (get_ch_in_room(ch) && !ch->in_veh && (time_info.hours >= 7 && time_info.hours <= 19) && !ROOM_FLAGGED(get_ch_in_room(ch), ROOM_INDOORS) && weather_info.sky == SKY_CLOUDLESS)
#define SPELL_IS_TRANSFORMATION_MANIPULATION(spell) (spell == SPELL_ARMOR || spell == SPELL_PHYSICALBARRIER || spell == SPELL_ASTRALBARRIER || spell == SPELL_ICESHEET || spell == SPELL_IGNITE || spell == SPELL_LIGHT || spell == SPELL_SHADOW)
#define SPELL_IS_CONTROL_MANIPULATION(spell) (FALSE /* Control Actions, Emotion, Thoughts; Influence -- none implemented */)

//  set_fighting(ch, vict); set_fighting(vict, ch);
#define SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST {WAIT_STATE(ch, (int) (OFFENSIVE_SPELL_WAIT_STATE_TIME));}

extern void die(struct char_data *ch);
extern void damage_equip(struct char_data *ch, struct char_data *vict, int power, int type);
extern void damage_obj(struct char_data *ch, struct obj_data *obj, int power, int type);
extern bool would_become_killer(struct char_data * ch, struct char_data * vict);
extern void send_mob_aggression_warnings(struct char_data *pc, struct char_data *mob);
extern bool mob_is_aggressive(struct char_data *ch, bool include_base_aggression);
extern bool can_hurt(struct char_data *ch, struct char_data *victim, int attacktype, bool include_func_protections);
extern bool process_single_boost(struct char_data *ch, int boost_attribute);
extern void _char_with_spell_from_room(struct char_data *ch, int spell_num, room_spell_t *room_spell_tracker);
extern void _char_with_spell_to_room(struct char_data *ch, int spell_num, room_spell_t *room_spell_tracker);
extern bool handle_player_docwagon_track(struct char_data *ch, char *argument);
extern void check_quest_destroy(struct char_data *ch, struct obj_data *obj);

void delete_spirit_or_elemental_from_entry(struct char_data *ch, struct spirit_data *sdata);

char modify_target_rbuf_for_newmagic[MAX_STRING_LENGTH];

bool focus_is_usable_by_ch(struct obj_data *focus, struct char_data *ch);

struct char_data *find_spirit_by_id(int spiritid, long playerid)
{
  for (struct char_data *ch = character_list; ch; ch = ch->next_in_character_list)
    if (IS_NPC(ch) && GET_ACTIVE(ch) == playerid && GET_GRADE(ch) == spiritid)
      return ch;
  return NULL;
}

void adept_release_spell(struct char_data *ch, bool end_spell)
{
  struct sustain_data *spell = GET_SUSTAINED(ch), *ospell = NULL;
  for (; spell; spell = spell->next)
    if (spell->spirit == ch)
      break;

  if (!spell) {
    mudlog("SYSERR: Could not find spell in adept_release_spell!", ch, LOG_SYSLOG, TRUE);
    return;
  }

  GET_SUSTAINED_NUM(ch)--;
  GET_SUSTAINED_FOCI(spell->other)--;
  spell->spirit = NULL;
  for (ospell = GET_SUSTAINED(spell->other); ospell; ospell = ospell->next)
    if (ospell->idnum == spell->idnum && ospell->other == ch) {
      ospell->spirit = NULL;
      break;
    }

  if (!ospell) {
    mudlog("SYSERR: Could not match spell with ospell in adept_release_spell!", ch, LOG_SYSLOG, TRUE);
    return;
  }

  strcpy(buf, spells[spell->spell].name);
  if (spell->spell == SPELL_INCATTR
      || spell->spell == SPELL_INCCYATTR
      || spell->spell == SPELL_DECATTR
      || spell->spell == SPELL_DECCYATTR)
  {
    snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "%s", attributes[spell->subtype]);
  }

  if (end_spell) {
    send_to_char(ch, "You deliberately misalign your powers and disrupt %s.\r\n", buf);
    send_to_char(spell->other, "You briefly feel the burden of your tattered %s spell fall back on to you before it fizzles away.\r\n", buf);
    end_sustained_spell(spell->other, ospell);
  } else {
    send_to_char(ch, "You stop sustaining %s.\r\n", buf);
    send_to_char(spell->other, "You suddenly feel the burden of your %s spell fall back on to you.\r\n", buf);
  }
}

void print_sust_list_for_debugging(struct char_data *viewer, struct char_data *vict, const char *context_str) {
  if (!IS_SENATOR(viewer))
    return;

  send_to_char(viewer, "DEBUG: %s %s sustaining the following spells %s:\r\n", 
               viewer == vict ? "You" : GET_CHAR_NAME(vict),
               viewer == vict ? "are" : "is",
               context_str);

  bool printed = FALSE;
  for (struct sustain_data *sust = GET_SUSTAINED(vict); sust; sust = sust->next) {
    send_to_char(viewer, " - %s (%s %s): idnum %d\r\n", 
                 spells[sust->spell].name,
                 sust->is_caster_record ? "cast BY" : "cast ON",
                 sust->other != vict ? GET_CHAR_NAME(sust->other) : "self",
                 sust->idnum);
    printed = TRUE;
  }
  if (!printed)
    send_to_char("  ...nothing\r\n", viewer);
  send_to_char("\r\n", viewer);
}

void end_sustained_spell(struct char_data *ch, struct sustain_data *sust)
{
  // print_sust_list_for_debugging(ch, ch, "at start of end_sustained_spell()");

  if (sust->is_caster_record) {
    switch (sust->spell) {
      case SPELL_SILENCE:
        if (ch->in_room) {
          _char_with_spell_from_room(ch, sust->spell, ch->in_room->silence);
        }
        break;
      case SPELL_SHADOW:
        if (ch->in_room) {
          _char_with_spell_from_room(ch, sust->spell, ch->in_room->shadow);
        }
        break;
      case SPELL_LIGHT:
        if (ch->in_room) {
          _char_with_spell_from_room(ch, sust->spell, ch->in_room->light);
        }
        break;
      case SPELL_POLTERGEIST:
        if (ch->in_room) {
          _char_with_spell_from_room(ch, sust->spell, ch->in_room->poltergeist);
        }
        break;
    }
  }

  // Var tracking for the heal spell.
  bool spell_is_heal = sust->spell == SPELL_HEAL;
  struct char_data *other = sust->other;

  // temp for REMOVE_FROM_LIST macro
  struct sustain_data *temp;

  // Remove the paired is_caster_record / cast-on record, if applicable.
  if (sust->other) {
    for (struct sustain_data *vsust = GET_SUSTAINED(sust->other); vsust; vsust = vsust->next) {
      if (sust->is_caster_record != vsust->is_caster_record && vsust->other == ch && vsust->idnum == sust->idnum && vsust->spell == sust->spell)
      {
        if (vsust->spirit) {
          if (GET_TRADITION(vsust->spirit) == TRAD_ADEPT)
            adept_release_spell(vsust->spirit, FALSE);
          else {
            GET_SUSTAINED_FOCI(sust->other)--;
            GET_SUSTAINED_NUM(vsust->spirit)--;
            GET_SUSTAINED(vsust->spirit) = NULL;
          }
        }
        // print_sust_list_for_debugging(ch, sust->other, "before removal from sust->other");
        REMOVE_FROM_LIST(vsust, GET_SUSTAINED(sust->other), next);
        // print_sust_list_for_debugging(ch, sust->other, "after removal from sust->other");
        delete vsust;
        // print_sust_list_for_debugging(ch, sust->other, "after deletion of already-removed record");
        break;
      }
    }
    if (sust->spell == SPELL_INVIS || sust->spell == SPELL_IMP_INVIS) {
      act("You blink and suddenly $n appears!", FALSE, sust->is_caster_record ? sust->other : ch, 0, 0, TO_ROOM);
      purge_invis_invis_resistance_records(sust->is_caster_record ? sust->other : ch);
    }
  }

  spell_modify(sust->is_caster_record ? sust->other : ch, sust, FALSE);
  REMOVE_FROM_LIST(sust, GET_SUSTAINED(ch), next);
  // print_sust_list_for_debugging(ch, ch, "after removal from own sust list");
  if (sust->focus)
  {
    GET_SUSTAINED_FOCI(sust->is_caster_record ? ch : sust->other)--;
    GET_FOCI(sust->is_caster_record ? ch : sust->other)--;
    GET_OBJ_VAL(sust->focus, 4)--;
  }
  if (sust->spirit)
  {
    GET_SUSTAINED_FOCI(ch)--;
    GET_SUSTAINED_NUM(sust->spirit)--;
    GET_SUSTAINED(sust->spirit) = NULL;
  }
  GET_SUSTAINED_NUM(sust->is_caster_record ? ch : sust->other)--;

  strcpy(buf, spells[sust->spell].name);

  switch (sust->spell) {
    case SPELL_INCATTR:
    case SPELL_INCCYATTR:
    case SPELL_DECATTR:
    case SPELL_DECCYATTR:
      strlcat(buf, attributes[sust->subtype], sizeof(buf));
      break;
  }

  send_to_char(sust->is_caster_record ? ch : sust->other, "You stop sustaining %s.\r\n", buf);
  delete sust;

  // Handle heal.
  if (spell_is_heal && other) {
    AFF_FLAGS(other).RemoveBit(AFF_HEALED);
    update_pos(other, TRUE);
    if (GET_POS(other) == POS_MORTALLYW) {
      alert_player_doctors_of_mort(other, NULL);
    }
  }
}

struct totem_bonus_t {
  int casting_skill_mods[NUM_SPELL_CATEGORY_TYPES + 1]; // this is 1-indexed, so we max out at 1 + number
  int conjuring_skill_mods[NUM_SPIRITS];
};

const struct totem_bonus_t totem_bonuses[NUM_TOTEMS] = {
//          na CO DE HE IL MA    HE CI FI FO DE MO RI SE PR MI ST WI LA SW
/*  0 */ { { 0, 0, 0, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* UNDEFINED */
/*  1 */ { { 0, 0, 0, 2, 0, 0}, { 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Bear */
/*  2 */ { { 0, 0, 0, 2,-1, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Buffalo */
/*  3 */ { { 0, 0, 0, 0, 2, 0}, { 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Cat */
/*  4 */ { { 0, 0, 0, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Coyote */
/*  5 */ { { 0, 0, 2, 0, 0, 0}, { 2, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Dog */
/*  6 */ { { 0,-1, 2, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0} },  /* Dolphin */
/*  7 */ { { 0, 0, 2, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 0, 0} },  /* Eagle */
/*  8 */ { { 0, 2, 2, 0,-1, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Gator */
/*  9 */ { { 0, 2, 0,-1, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Lion */
/* 10 */ { { 0,-2, 2, 2, 0, 0}, { 2, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Mouse */
//          na CO DE HE IL MA    HE CI FI FO DE MO RI SE PR MI ST WI LA SW
/* 11 */ { { 0, 0, 0, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Owl */
/* 12 */ { { 0,-1, 0, 0, 0, 2}, { 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Raccoon */
/* 13 */ { { 0,-1, 2, 0, 2, 0}, { 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Rat */
/* 14 */ { { 0, 0, 0, 0, 0, 2}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 0, 0} },  /* Raven */
/* 15 */ { { 0, 2, 2, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0} },  /* Shark */
/* 16 */ { { 0, 0, 2, 2, 2, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Snake */
/* 17 */ { { 0, 2, 2, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Wolf */
/* 18 */ { { 0, 2, 0, 0, 0, 0}, { 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Badger */
/* 19 */ { { 0, 0, 2, 0, 0, 2}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0} },  /* Bat */
/* 20 */ { { 0, 2, 0, 0,-1, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Boar */
//          na CO DE HE IL MA    HE CI FI FO DE MO RI SE PR MI ST WI LA SW
/* 21 */ { { 0, 1, 1, 2, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Bull */
/* 22 */ { { 0, 2, 0,-1, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Cheetah */
/* 23 */ { { 0, 2, 0, 0, 2, 0}, { 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Cobra */
/* 24 */ { { 0, 0, 0, 0,-1, 0}, { 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0} },  /* Crab */
/* 25 */ { { 0, 2, 0, 0, 1, 0}, { 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0} },  /* Crocodile */
/* 26 */ { {0,-99, 1, 2, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0} },  /* Dove */
/* 27 */ { { 0,-2, 0, 1, 0, 0}, { 0, 0, 0, 2, 2, 2, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Elk */
/* 28 */ { { 0,-1, 2, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Fish */
/* 29 */ { { 0,-1, 0, 0, 2, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Fox */
/* 30 */ { { 0,-1, 0, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Gecko - special spells, see switch */
//          na CO DE HE IL MA    HE CI FI FO DE MO RI SE PR MI ST WI LA SW
/* 31 */ { { 0, 1, 2, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Goose */
/* 32 */ { { 0, 0, 0, 2, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Horse */
/* 33 */ { { 0, 2, 0,-1, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Hyena */
/* 34 */ { { 0,-0, 2, 0, 2, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Jackal */
/* 35 */ { { 0, 0, 2,-1, 0, 0}, { 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Jaguar */
/* 36 */ { { 0, 2, 0, 2, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Leopard */
/* 37 */ { { 0, 0, 0, 2, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Lizard */
/* 38 */ { { 0,-1, 0, 0, 0, 2}, { 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Monkey */
/* 39 */ { { 0,-1, 0, 0, 2, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Otter */
/* 40 */ { { 0, 0, 0, 0, 2, 0}, { 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Parrot */
//          na CO DE HE IL MA    HE CI FI FO DE MO RI SE PR MI ST WI LA SW
/* 41 */ { { 0, 1, 0,-1, 0, 0}, { 0, 0, 0, 2, 2, 2, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Polecat - special spells, see switch */
/* 42 */ { { 0,-2, 2, 0, 1, 0}, { 0, 0, 0, 2, 2, 2, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Prairie dog */
/* 43 */ { { 0, 0, 0, 0, 2, 0}, { 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Puma */
/* 44 */ { { 0, 0, 0, 2, 0, 0}, { 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Python */
/* 45 */ { { 0, 2, 0, 0, 2, 0}, {-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1} },  /* Scorpion */
/* 46 */ { { 0, 0, 0, 0, 2, 0}, { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1} },  /* Spider */
/* 47 */ { { 0, 0, 0, 2, 2,-1}, { 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Stag */
/* 48 */ { { 0,-2, 0, 0, 2, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Turtle */
/* 49 */ { { 0, 2, 0, 0,-1, 0}, { 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0} },  /* Whale */
/* 50 */ { { 0, 2, 2, 2, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Sun */
//          na CO DE HE IL MA    HE CI FI FO DE MO RI SE PR MI ST WI LA SW
/* 51 */ { { 0, 0, 0, 0, 2, 0}, { 0, 0, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 2, 2} },  /* Lover */
/* 52 */ { { 0, 0, 0, 0, 2, 0}, { 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Seductress */
/* 53 */ { { 0, 0, 0, 0, 2, 0}, { 0, 0, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 2, 2} },  /* Siren */
/* 54 */ { { 0, 0, 0, 2, 0, 0}, { 2, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Oak */
/* 55 */ { { 0,-1, 1, 0, 2, 0}, { 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 1} },  /* Moon */
/* 56 */ { { 0, 0, 0, 0,-1, 2}, { 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Mountain */
/* 57 */ { { 0, 0, 0, 2, 0, 0}, { 2, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0} },  /* Sea */
/* 58 */ { { 0,-1, 0, 2, 0, 0}, { 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0} },  /* Stream */
/* 59 */ { { 0, 0, 2, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 0, 0} },  /* Wind */
/* 60 */ { { 0, 2, 0, 0, 0, 2}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Adversary */
//          na CO DE HE IL MA    HE CI FI FO DE MO RI SE PR MI ST WI LA SW
/* 61 */ { { 0, 0, 0, 0, 2, 0}, { 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Bacchus */
/* 62 */ { { 0,-1, 0, 0, 0, 0}, { 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Creator */
/* 63 */ { { 0, 0, 0, 2, 0, 0}, { 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Dark King */
/* 64 */ { { 0, 3,-1, 0,-1, 0}, { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Dragonslayer */
/* 65 */ { { 0, 0, 2, 0,-1, 2}, { 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Fire-Bringer */
/* 66 */ { { 0, 2, 0, 0, 0, 0}, { 0, 0, 0, 2, 2, 2, 0, 0, 2, 0, 0, 0, 0, 0} },  /* Horned Man */
/* 67 */ { { 0,-1, 0, 0, 0, 2}, { 0, 0, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 2, 2} },  /* Sea King */
/* 68 */ { { 0, 0, 2, 0, 0, 2}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0} },  /* Sky Father */
/* 69 */ { { 0, 0, 2, 0, 2, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0} },  /* Wild Huntsman */
/* 70 */ { { 0, 2, 2, 0,-1, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Wise Warrior */
//          na CO DE HE IL MA    HE CI FI FO DE MO RI SE PR MI ST WI LA SW
/* 71 */ { { 0, 0, 0, 2, 0, 0}, { 0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 0, 0, 2, 2} },  /* Great Mother */
/* 72 */ { { 0, 0, 0, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Moon Maiden */
/* 73 */ { { 0, 0, 0, 0, 0, 0}, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Trickster */
/* 74 */ { { 0, 0, 0, 2, 0, 0}, { 0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 0, 0, 2, 2} },  /* Father Tree */
/* 75 */ { { 0, 0, 2, 0, 0, 2}, { 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0} },  /* Dragon */
};

void totem_bonus(struct char_data *ch, int action, int type, int &target, int &skill)
{
  extern struct time_info_data time_info;
  if (GET_TOTEM(ch) == TOTEM_OWL) {
    if (time_info.hours > 6 && time_info.hours < 19)
      target += 2;
    else
      skill += 2;
  } else if (GET_TOTEM(ch) == TOTEM_RAVEN) {
    if (ROOM_FLAGGED(get_ch_in_room(ch), ROOM_INDOORS) || SECT(get_ch_in_room(ch)) == SPIRIT_HEARTH)
      target += 1;
  } else if (GET_TOTEM(ch) == TOTEM_SNAKE && CH_IN_COMBAT(ch)) {
    skill--;
  } else if (GET_TOTEM(ch) == TOTEM_BAT || GET_TOTEM(ch) == TOTEM_PUMA) {
    if (CH_IN_SUNLIGHT(ch) || (GET_TOTEM(ch) == TOTEM_PUMA && get_ch_in_room(ch)->crowd > 4))
      target += 2;
  } else if (GET_TOTEM(ch) == TOTEM_WIND) {
    if (ch->in_veh || ROOM_FLAGGED(get_ch_in_room(ch), ROOM_INDOORS) || SECT(get_ch_in_room(ch)) == SPIRIT_HEARTH)
      target += 2;
  } else if (GET_TOTEM(ch) == TOTEM_SCORPION && (time_info.hours > 6 && time_info.hours < 19)) {
    target += 2;
  } else if (GET_TOTEM(ch) == TOTEM_SPIDER && OUTSIDE(ch)) {
    target += 1;  // MitS 157: +2 in the open, away from immediate shelter (which we can't check for)
  }

  if (action == SPELLCASTING)
  {
    int spell = type;
    int category = spells[spell].category;
    skill += totem_bonuses[GET_TOTEM(ch)].casting_skill_mods[category];

    switch (GET_TOTEM(ch)) {
      case TOTEM_GECKO:
        if (category == GET_TOTEMSPIRIT(ch))
          skill += 2;
        break;
      case TOTEM_POLECAT:
        if (category == COMBAT && (time_info.hours < 6 || time_info.hours > 19))
          skill++;
        break;
      case TOTEM_MOON:
      case TOTEM_SEA:
        // Bonus to manipulation applies only to transformation manips.
        if (category == MANIPULATION && SPELL_IS_TRANSFORMATION_MANIPULATION(spell))
          skill += 2;
        break;
      case TOTEM_SIREN:
        // Bonus to manipulation applies only to control manips (NERPs).
        if (category == MANIPULATION && SPELL_IS_CONTROL_MANIPULATION(spell))
          skill += 2;
        // TN penalty when in combat with more than one foe. Should technically include people shooting from around you too.
        if (ch->in_room) {
          int fighting_count = 0;
          for (struct char_data *tmp = ch->in_room->people; tmp; tmp = tmp->next_in_room) {
            if (FIGHTING(tmp) == ch && ++fighting_count >= 2) {
              target++;
              break;
            }
          }
        }
        break;
      case TOTEM_LOVER:
      case TOTEM_SEDUCTRESS:
        if (category == MANIPULATION && SPELL_IS_CONTROL_MANIPULATION(spell))
          skill += 2;
        break;
    }
  } else if (action == CONJURING)
  {
    skill += totem_bonuses[GET_TOTEM(ch)].conjuring_skill_mods[type];

    switch (GET_TOTEM(ch)) {
    case TOTEM_LEOPARD:
      if (GET_ASPECT(ch) == ASPECT_FULL && (time_info.hours < 6 || time_info.hours > 19))
        skill += 2;
      break;
    case TOTEM_LIZARD:
    case TOTEM_GATOR:
    case TOTEM_SNAKE:
    case TOTEM_WOLF:
    case TOTEM_FISH:
    case TOTEM_GOOSE:
    case TOTEM_OTTER:
    case TOTEM_TURTLE:
      if (GET_TOTEMSPIRIT(ch) == type)
        skill += 2;
      break;
    case TOTEM_SUN:
      if (GET_ASPECT(ch) == ASPECT_FULL) {
        {
          if (CH_IN_SUNLIGHT(ch)) {
            skill += 2;
          }
          // +2 TN for conjuring at night.
          else if (time_info.hours < 6 || time_info.hours > 19) {
            target += 2;
          }
        }
      }
      break;
    }
  }
}

void aspect_bonus(struct char_data *ch, int action, int spell_idx, int &target, int &skill)
{
  if (action == SPELLCASTING) {
    int type = spells[spell_idx].category;
  	switch (GET_ASPECT(ch)) {
      case ASPECT_EARTHMAGE:
        if (type == MANIPULATION)
          skill += 2;
        else if (type == DETECTION)
          skill -= 1;
        break;
      case ASPECT_AIRMAGE:
        if (type == DETECTION)
          skill += 2;
        else if (type == MANIPULATION)
          skill -= 1;
        break;
      case ASPECT_FIREMAGE:
        if (type == COMBAT)
          skill += 2;
        else if (type == ILLUSION)
          skill -= 1;
        break;
      case ASPECT_WATERMAGE:
        if (type == ILLUSION)
          skill += 2;
        else if (type == COMBAT)
          skill -= 1;
        break;
      }
   } else {
     char oopsbuf[500];
     snprintf(oopsbuf, sizeof(oopsbuf), "SYSERR: Received unknown action type %d to aspect_bonus!", action);
     mudlog(oopsbuf, ch, LOG_SYSLOG, TRUE);
   }
}

void aspect_conjuring_bonus(struct char_data *ch, int action, int type, int &target, int &skill)
{
  if (action == CONJURING)
  {
    switch (GET_ASPECT(ch)) {
      case ASPECT_EARTHMAGE:
        if (type == ELEM_EARTH) {
          skill += 2;
          act("Skill +2: aspect", FALSE, ch, 0, 0, TO_ROLLS);
       } else if (type == ELEM_AIR) {
          skill -= 1;
          act("Skill -1: aspect", FALSE, ch, 0, 0, TO_ROLLS);
        }
        break;
      case ASPECT_AIRMAGE:
        if (type == ELEM_AIR) {
          skill += 2;
          act("Skill +2: aspect", FALSE, ch, 0, 0, TO_ROLLS);
        } else if (type == ELEM_EARTH) {
          skill -= 1;
          act("Skill -1: aspect", FALSE, ch, 0, 0, TO_ROLLS);
        }
        break;
      case ASPECT_FIREMAGE:
        if (type == ELEM_FIRE) {
          skill += 2;
          act("Skill +2: aspect", FALSE, ch, 0, 0, TO_ROLLS);
        } else if (type == ELEM_WATER) {
          skill -= 1;
          act("Skill -1: aspect", FALSE, ch, 0, 0, TO_ROLLS);
        }
        break;
      case ASPECT_WATERMAGE:
        if (type == ELEM_WATER) {
          skill += 2;
          act("Skill +2: aspect", FALSE, ch, 0, 0, TO_ROLLS);
        } else if (type == ELEM_FIRE) {
          skill -= 1;
          act("Skill -1: aspect", FALSE, ch, 0, 0, TO_ROLLS);
        }
        break;
      }
   } else {
     char oopsbuf[500];
     snprintf(oopsbuf, sizeof(oopsbuf), "SYSERR: Received unknown action type %d to aspect_conjuring_bonus!", action);
     mudlog(oopsbuf, ch, LOG_SYSLOG, TRUE);
   }
}

void end_spirit_existance(struct char_data *ch, bool message)
{
  struct char_data *tempc;
  for (struct descriptor_data *d = descriptor_list; d; d = d->next) {
    tempc = d->original ? d->original : d->character;
    if (tempc && GET_IDNUM(tempc) == GET_ACTIVE(ch))
    {
      for (struct spirit_data *spirit = GET_SPIRIT(tempc); spirit; spirit = spirit->next)
        if (spirit->id == GET_GRADE(ch)) {
          struct spirit_data *temp;
          REMOVE_FROM_LIST(spirit, GET_SPIRIT(tempc), next);
          delete spirit;
          break;
        }
      GET_NUM_SPIRITS(tempc)--;
      if (message && d->character)
        send_to_char(d->character, "%s returns to the metaplanes, its existence in this world finished.\r\n", CAP(GET_NAME(ch)));

      GET_ELEMENTALS_DIRTY_BIT(tempc) = TRUE;
      break;
    }
  }
  extract_char(ch);
}

void elemental_fulfilled_services(struct char_data *ch, struct char_data *mob, struct spirit_data *spirit)
{
  if (spirit->services < 1 && !(MOB_FLAGGED(mob, MOB_SPIRITGUARD) || MOB_FLAGGED(mob, MOB_STUDY) || GET_SUSTAINED(mob) || GET_SUSTAINED_NUM(mob) || CH_IN_COMBAT(mob)))
  {
    send_to_char(ch, "Its services fulfilled, %s departs to the metaplanes.\r\n", CAP(GET_NAME(mob)));
    GET_ELEMENTALS_DIRTY_BIT(ch) = TRUE;
    delete_spirit_or_elemental_from_entry(ch, spirit);
  }
}

bool conjuring_drain(struct char_data *ch, int force)
{
  int drain = 0;
  if (force <= GET_CHA(ch) / 2)
    drain = LIGHT;
  else if (force <= GET_CHA(ch))
    drain = MODERATE;
  else if (force > GET_CHA(ch) * 1.5)
    drain = DEADLY;
  else
    drain = SERIOUS;

  char buf[1000];
  snprintf(buf, sizeof(buf), "conjuring_drain: TN %d w/ %s damage, additional TN modifiers: ", force, GET_WOUND_NAME(drain));

  // SR3 p162: Add +2 to drain power for each sustained spell that's not being sustained by a focus.
  force += sustain_modifier(ch, buf, sizeof(buf));

  if (GET_BACKGROUND_AURA(get_ch_in_room(ch)) != AURA_POWERSITE) {
    int background_tn_boost = GET_BACKGROUND_COUNT(get_ch_in_room(ch)) / 2;
    if (background_tn_boost > 0) {
      force += background_tn_boost;
      buf_mod(buf, sizeof(buf), "background count", background_tn_boost);
    }
  }

  int staged_damage = stage(-success_test(GET_CHA(ch), force), drain);
  drain = convert_damage(staged_damage);

  snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "; staged damage after charisma test is %s.", GET_WOUND_NAME(staged_damage));
  act(buf, FALSE, ch, NULL, NULL, TO_ROLLS);

  return damage(ch, ch, drain, TYPE_SPELL_DRAIN, (force > GET_MAG(ch) / 100));
}

void magic_perception(struct char_data *ch, int force, int spell)
{
  int base = 4 + (int)(GET_MAG(ch) / 100) - force;
  int skill = 0;
  int starg = 0;

  totem_bonus(ch, SPELLCASTING, spell, starg, skill);

  if (skill > 0)
    base--;

  for (struct char_data *vict = ch->in_veh ? ch->in_veh->people : ch->in_room->people; vict; vict = ch->in_veh ? vict->next_in_veh : vict->next_in_room) {
    // You and your charmies don't see / get alarmed by your casts.
    if (ch == vict || (IS_NPC(vict) && vict->master == ch)) {
      continue;
    }

    // Those who can't see you are not alarmed.
    if (!CAN_SEE(vict, ch)) {
      continue;
    }

    int target = base;

    if (GET_MAG(vict) > 0)
      target -= 2;
    if (SEES_ASTRAL(vict))
      target -= 2;

    if (success_test(GET_INT(vict) + (GET_TRADITION(vict) == TRAD_ADEPT ? GET_POWER(vict, ADEPT_IMPROVED_PERCEPT) : 0), target)) {
      if (SEES_ASTRAL(vict))
        act("You notice $n manipulating the astral plane.", FALSE, ch, 0, vict, TO_VICT);
      else act("You notice $n performing magic.", TRUE, ch, 0, vict, TO_VICT);

      if (IS_NPNPC(vict) && !IS_NPC(ch)) {
        int alert_threshold = GET_SECURITY_LEVEL(get_ch_in_room(vict)) * 5;

        if (mob_is_aggressive(vict, TRUE) || MOB_FLAGGED(vict, MOB_GUARD)) {
          alert_threshold += 10;
        }
        else if (MOB_FLAGGED(vict, MOB_HELPER)) {
          alert_threshold += 5;
        }

        bool alert_state_should_be_alarm = number(0, MAX_ZONE_SECURITY_RATING * 4) * 5 <= alert_threshold;

        // Alert/alarm NPCs when they see casting around them.
        if (alert_state_should_be_alarm) {
          extend_mob_alarm_time(vict, ch, 20);
        } else {
          set_mob_alert(vict, 15);
        }

#ifdef GUARDS_ATTACK_MAGES
        // Never initiate combat between non-killables/wimpys and PCs.
        if (!can_hurt(vict, ch) || !MOB_FLAGGED(vict, MOB_WIMPY))
          continue;

        // Guards and fighters don't like people casting magic around them.
        if (mob_is_alarmed_by_ch(vict, ch) || MOB_FLAGGED(vict, MOB_GUARD) || mob_is_aggressive(vict, TRUE)) {
          send_mob_aggression_warnings(ch, vict);
          set_fighting(vict, ch);
        }
#endif
      }
    }
  }
}

bool spell_drain(struct char_data *ch, int spell_idx, int force, int drain_damage, bool minus_one_sustained) {
  /*
    deals drain damage to a caster

    params:
      ch: the character who's soaking the drain
      type: the index of the spell that's being cast (SPELL_MANABOLT etc)
      force: the force it's cast at
      drain_damage: the damage code (1=Light, etc)
      minus_one_sustained: Set to TRUE if we've just created a non-focus-sustained spell before invoking this.

    returns TRUE on ch's death, FALSE otherwise
  */
  char buf[MAX_STRING_LENGTH];

  int target = (int)(force / 2);
  int success = 0;

  // NPCs that are not in combat do not face spell drain.
  if (IS_NPC(ch) && !ch->desc && !FIGHTING(ch)) {
    act("$n: Skipping spell drain, NPC not in combat.", TRUE, ch, 0, 0, TO_ROLLS);
    return FALSE;
  }

  snprintf(buf, sizeof(buf), "spell_drain (%s, %d, %d, %d, %d): ", GET_CHAR_NAME(ch), spell_idx, force, drain_damage, minus_one_sustained);
  //  We don't use modify_target here since wound penalties don't apply to damage resistance tests. -LS
  // strlcpy(rbuf, "Spell drain modify_target results: ", sizeof(rbuf));
  // target += modify_target_rbuf_magical(ch, ENDOF(rbuf), sizeof(rbuf));
  // act(rbuf, FALSE, ch, NULL, NULL, TO_ROLLS);

  // Target then adds the drain modifier of the spell.
  int drainpower = spells[spell_idx].drainpower;
  target += drainpower;
  buf_mod(buf, sizeof(buf), "drainpower", drainpower);

  // If we're in a non-powersite background aura room, add half its rating to the TN.
  if (GET_BACKGROUND_AURA(get_ch_in_room(ch)) != AURA_POWERSITE) {
    int background_tn_boost = GET_BACKGROUND_COUNT(get_ch_in_room(ch)) / 2;
    if (background_tn_boost != 0) {
      target += background_tn_boost;
      buf_mod(buf, sizeof(buf), "background count", background_tn_boost);
    }
  }

  // SR3 p162: Add +2 to drain power for each sustained spell that's not being sustained by a focus.
  target += sustain_modifier(ch, buf, sizeof(buf), minus_one_sustained);

  // Set our drain damage values.
  {
    // If this spell has no damage value set, it's not a combat spell-- this will be stuff like Combat Sense with drain code S=3.
    if (!drain_damage) {
      drain_damage = spells[spell_idx].draindamage;
    }

    // Otherwise, if the spell has a damage value set, then we tack on the draindamage value in addition to this.
    else if (spell_idx) {
      drain_damage += UNPACK_VARIABLE_DRAIN_DAMAGE(spells[spell_idx].draindamage);

      // MitS p54
      int overdeadly_bump = 0;
      while (drain_damage > DEADLY) {
        drain_damage--;
        target += 2;
        overdeadly_bump += 2;
      }
      if (overdeadly_bump) {
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " over-deadly drain +%d", overdeadly_bump);
      }
    }

    // Otherwise, we got a spell with both no spell idx and no damage code. This generally means this is an adept boosted-attribute drain.
    else {}
  }

  /* https://www.shadowrunrpg.com/resources/sr3faq.html
      Q: What happens if a spell with a Drain Code of Damage Level -1 is cast at Light?
      A: All spells have a minimum Drain of Light, so the caster will still face Light Drain.  */
  drain_damage = MAX(drain_damage, LIGHT);

  act(buf, FALSE, ch, NULL, NULL, TO_ROLLS);

  // Allow others to see that you're casting.
  if (GET_TRADITION(ch) != TRAD_ADEPT)
    magic_perception(ch, force, spell_idx);

  // Write our rolls info.
  int original_damage = drain_damage;
  int dice = GET_WIL(ch) + GET_DRAIN(ch);
  success = success_test(dice, target);
  int staged_damage = stage(-success, drain_damage);
  drain_damage = convert_damage(staged_damage);
  snprintf(buf, sizeof(buf), "Drain Test: F:%d%s TN:%d Dice: %d. Rolled %d successes, staged damage is %s (%d boxes).",
           force,
           GET_WOUND_NAME(original_damage),
           target,
           dice,
           success,
           GET_WOUND_NAME(staged_damage),
           drain_damage
          );
  act(buf, FALSE, ch, NULL, NULL, TO_ROLLS);

  if (drain_damage <= 0)
    return FALSE;

  return damage(ch, ch, drain_damage, TYPE_SPELL_DRAIN, (force > GET_MAG(ch) / 100 || IS_PROJECT(ch)));
}

struct char_data *find_target_at_range(struct char_data *ch, char *name, char *direction)
{
  return NULL;
}
bool create_sustained(struct char_data *ch, struct char_data *vict, int spell, int force, int sub, int success, int time_to_take_effect)
{
  /* Use to create a sustained spell structure on:
     - the ch (as caster)
     - the vict (as person affected by spell)

     Params:
     - ch (caster)
     - vict (affected, may be the same as ch)
     - spell, force, sub: spell idx, force of casting, subtype (or 0 if none)
     - success: how many successes we rolled
     - time_to_take_effect: for certain spells, how long before it becomes permanent

     Returns TRUE if ch IS NOW SUSTAINING IT RAW DOG STYLE, otherwise returns FALSE (sustained by focus, spirit, adept, whatever)
  */

  struct obj_data *focus = NULL;

#ifdef DIES_IRAE
  if (GET_FOCI(ch) >= GET_INT(ch)) {
    act("Skipping sustaining focus activation check: Already at cap (intelligence).", FALSE, ch, 0, 0, TO_ROLLS);
  } else {
#else
  {
#endif
    char focus_selection_rolls_msg[MAX_STRING_LENGTH];
    for (int i = 0; !focus && i < NUM_WEARS; i++) {
      struct obj_data *temp_focus = GET_EQ(ch, i);

      // Check to make sure this is a sustaining focus.
      if (!temp_focus || GET_OBJ_TYPE(temp_focus) != ITEM_FOCUS || GET_FOCUS_TYPE(temp_focus) != FOCI_SUSTAINED) {
        continue;
      }

      // Check for invalid focus.
      if (GET_FOCUS_ACTIVATED(temp_focus)
          || GET_FOCUS_BONDED_SPIRIT_OR_SPELL(temp_focus) != spell
          || GET_FOCUS_FORCE(temp_focus) < force
          || !focus_is_usable_by_ch(temp_focus, ch))
      {
        snprintf(focus_selection_rolls_msg, sizeof(focus_selection_rolls_msg), "Skipping sustaining focus %s (%ld): %s, %s (%d vs %d), %s (%d vs %d), %s",
              GET_OBJ_NAME(temp_focus),
              GET_OBJ_VNUM(temp_focus),
              GET_FOCUS_ACTIVATED(temp_focus) ? "^ralready in use^n" : "not already activated",
              GET_FOCUS_BONDED_SPIRIT_OR_SPELL(temp_focus) != spell ? "^rwrong spell^n" : "right spell",
              GET_FOCUS_BONDED_SPIRIT_OR_SPELL(temp_focus),
              spell,
              GET_FOCUS_FORCE(temp_focus) < force ? "^rlow force^n" : "adequate force",
              GET_FOCUS_FORCE(temp_focus),
              force,
              !focus_is_usable_by_ch(temp_focus, ch) ? "^runusable^n" : "usable"
              );
        act(focus_selection_rolls_msg, 0, ch, 0, 0, TO_ROLLS);
        continue;
      }

      // Valid focus.
      focus = temp_focus;
      snprintf(focus_selection_rolls_msg, sizeof(focus_selection_rolls_msg), "Using sustaining focus %s (%ld).",
              GET_OBJ_NAME(temp_focus),
              GET_OBJ_VNUM(temp_focus)
              );
      act(focus_selection_rolls_msg, 0, ch, 0, 0, TO_ROLLS);
      break;
    }
  }

  GET_SUSTAINED_NUM(ch)++;
  if (focus)
  {
    GET_SUSTAINED_FOCI(ch)++;
    GET_FOCUS_ACTIVATED(focus)++;
    GET_FOCI(ch)++;
    send_to_char(ch, "You shift the mental burden of sustaining your spell to %s.\r\n", decapitalize_a_an(focus));
  } else {
    send_to_char("^yYour mental burden increases from sustaining your new spell.^n\r\n", ch);
    if (PRF_FLAGGED(ch, PRF_SEE_TIPS) && GET_TKE(ch) <= 50) {
      if (force <= 4) {
        send_to_char("^[F222](OOC: Sustaining spells is taxing! You should see if you can find a sustaining focus to carry your spell.)^n\r\n", ch);
      } else {
        send_to_char("^[F222](OOC: Sustaining spells is taxing! Best to avoid combat while doing this.)^n\r\n", ch);
      }
    }
  }
  struct sustain_data *sust = new sustain_data;
  sust->spell = spell;
  sust->subtype = sub;
  sust->force = force;
  sust->success = success;
  sust->other = vict;
  sust->is_caster_record = TRUE;
  sust->time_to_take_effect = time_to_take_effect;
  sust->idnum = number(0, 100000);
  sust->next = GET_SUSTAINED(ch);
  sust->focus = focus;
  GET_SUSTAINED(ch) = sust;
  struct sustain_data *vsust = new sustain_data;
  *vsust = *sust;
  vsust->is_caster_record = FALSE;
  vsust->other = ch;
  vsust->next = GET_SUSTAINED(vict);
  vsust->focus = focus;
  GET_SUSTAINED(vict) = vsust;
  spell_modify(vict, vsust, TRUE);

  // Returns TRUE if character is sustaining directly, FALSE if using focus etc.
  return focus == NULL;
}

void spell_bonus(struct char_data *ch, int spell, int &skill, int &target)
{
  struct room_data *in_room = get_ch_in_room(ch);

  if (GET_BACKGROUND_AURA(in_room) == AURA_POWERSITE) {
    skill += GET_BACKGROUND_COUNT(in_room);
  } else if (GET_BACKGROUND_COUNT(in_room) > 1){
    send_to_char("The tainted mana here resists your control.\r\n", ch);
    target += GET_BACKGROUND_COUNT(in_room);
  }

  switch (GET_TRADITION(ch)) {
    case TRAD_SHAMANIC:
      totem_bonus(ch, SPELLCASTING, spell, target, skill);
      break;
    case TRAD_HERMETIC:
      if (GET_SPIRIT(ch) && spells[spell].category != HEALTH) {
        aspect_bonus(ch, SPELLCASTING, spell, target, skill);
        for (struct spirit_data *spirit = GET_SPIRIT(ch); spirit; spirit = spirit->next) {
          if ( (   (spells[spell].category == MANIPULATION && spirit->type == ELEM_EARTH)
                || (spells[spell].category == COMBAT && spirit->type == ELEM_FIRE)
                || (spells[spell].category == ILLUSION && spirit->type == ELEM_WATER)
                || (spells[spell].category == DETECTION && spirit->type == ELEM_AIR))
              && spirit->called == TRUE)
            {
            struct char_data *mob = find_spirit_by_id(spirit->id, GET_IDNUM(ch));
            if (mob && MOB_FLAGGED(mob, MOB_AIDSORCERY)) {
              send_to_char(ch, "%s aids your spell casting.\r\n", CAP(GET_NAME(mob)));
              MOB_FLAGS(mob).RemoveBit(MOB_AIDSORCERY);
              skill += GET_LEVEL(mob);
            }
          }
        }
      }
    break;

  }

  int max_specific_spell = 0;
  int max_spell_category = 0;
  bool used_expendable = FALSE;

  if (GET_FOCI(ch) > 0) {
    for (int wearloc = 0; wearloc < NUM_WEARS; wearloc++) {
      struct obj_data *eq = GET_EQ(ch, wearloc);
      if (eq
          && GET_OBJ_TYPE(eq) == ITEM_FOCUS
          && focus_is_usable_by_ch(eq, ch)
          && GET_FOCUS_ACTIVATED(eq))
      {
        switch (GET_FOCUS_TYPE(eq)) {
          case FOCI_EXPENDABLE:
            if (!used_expendable && spells[spell].category == GET_FOCUS_BONDED_SPIRIT_OR_SPELL(eq)) {
              skill += GET_FOCUS_FORCE(eq);
              send_to_char(ch, "Its energies expended, %s crumbles away.\r\n", decapitalize_a_an(GET_OBJ_NAME(eq)));
              extract_obj(eq);
              used_expendable = TRUE;
            }
            break;
          case FOCI_SPEC_SPELL:
            if (spell == GET_FOCUS_BONDED_SPIRIT_OR_SPELL(eq))
              max_specific_spell = MAX(max_specific_spell, GET_FOCUS_FORCE(eq));
            break;
          case FOCI_SPELL_CAT:
            if (spells[spell].category == GET_FOCUS_BONDED_SPIRIT_OR_SPELL(eq))
              max_spell_category = MAX(max_spell_category, GET_FOCUS_FORCE(eq));
            break;
        }
      }
    }
  }
  skill += max_spell_category + max_specific_spell;
}

bool find_duplicate_spell(struct char_data *ch, struct char_data *vict, int spell, int sub)
{
  if (spells[spell].duration == INSTANT)
    return FALSE;

  if (!ch || spell < 0 || spell >= MAX_SPELLS || sub < 0) {
    mudlog_vfprintf(ch, LOG_SYSLOG, "SYSERR: Received invalid parameter to find_duplicate_spell(%s, %s, %d, %d)",
                    GET_CHAR_NAME(ch),
                    GET_CHAR_NAME(vict),
                    spell,
                    sub);
    return TRUE;
  }

  struct sustain_data *sus;
  if (!vict || vict == ch)
    sus = GET_SUSTAINED(ch);
  else
    sus = GET_SUSTAINED(vict);
  for (; sus; sus = sus->next) {
    if (!sus->is_caster_record && sus->spell == spell && sus->subtype == sub) {
      send_to_char(ch, "%s are already affected by %s.\r\n", 
                   (!vict || vict == ch) ? "You" : "They", 
                   spells[spell].name);
      return TRUE;
    }
  }
  return FALSE;
}

#ifdef IS_BUILDPORT
#define CSV_DEBUG(reason) if (!ch->desc) { char msgbuf[1000]; snprintf(msgbuf, sizeof(msgbuf), "Can't cast %s on %s: %s", spells[spell].name, GET_CHAR_NAME(vict), reason); act(msgbuf, FALSE, ch, 0, 0, TO_ROLLS); }
#else
#define CSV_DEBUG(reason)
#endif

bool check_spell_victim(struct char_data *ch, struct char_data *vict, int spell, char *buf)
{
  // If there's no victim, bail out.
  if (!vict) {
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", buf);
    CSV_DEBUG("No victim");
    return FALSE;
  }

  if (IS_IGNORING(vict, is_blocking_ic_interaction_from, ch)) {
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", buf);
    CSV_DEBUG("Ignored victim");
    return FALSE;
  }

  if (IS_PC_CONJURED_ELEMENTAL(vict) && spells[spell].category != COMBAT) {
    send_to_char("You can't cast spells on elementals.\r\n", ch);
    CSV_DEBUG("Target is elemental");
    return FALSE;
  }

  bool ch_is_astral = IS_ASTRAL(ch);
  bool vict_is_astral = IS_ASTRAL(vict);

  // Don't allow astral characters to cast on beings with no astral presence.
  if (ch_is_astral && !SEES_ASTRAL(vict)) {
    send_to_char(ch, "%s isn't accessible from the astral plane.\r\n", capitalize(GET_CHAR_NAME(vict)));
    CSV_DEBUG("Target inaccessible from astral");
    return FALSE;
  }

  // Sanity check: If the victim is astral and the character cannot perceive astral, bail out and log the error.
  if (vict_is_astral && !SEES_ASTRAL(ch)) {
    mudlog("SYSERR: check_spell_victim received a projecting/astral vict from a char who could not see them!", ch, LOG_SYSLOG, TRUE);
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", buf);
    CSV_DEBUG("Target is inaccessible astral?");
    return FALSE;
  }

  // Physical spells will have no effect on astral beings, so don't let them cast.
  if (spells[spell].physical && IS_ASTRAL(vict)) {
    send_to_char(ch, "%s has no physical form for that spell to affect.\r\n", capitalize(GET_CHAR_NAME(vict)));
    CSV_DEBUG("Physical spell vs non-physical target");
    return FALSE;
  }

#ifdef DIES_IRAE
  // If you can only see your victim through ultrasound, you can't cast on them (M&M p18).
  // TODO: This needs to be rewritten.
  deliberately breaking statement for dies irae compilation
  if (has_vision(ch, VISION_ULTRASONIC) && !has_natural_vision(ch, VISION_ULTRASONIC)) {
    send_to_char("External ultrasound systems don't provide direct viewing-- your magic has nothing to lock on to!\r\n", ch);
    return FALSE;
  }
#endif

  return TRUE;
}

int reflect_spell(struct char_data *ch, struct char_data *vict, int spell, int force, int sub, int target, int &success)
{
  char rolls_buf[5000];
  int successes = success_test(GET_REFLECT(vict), force);
  success -= successes;

  snprintf(rolls_buf, sizeof(rolls_buf), "Spell reflect: Rolling %d dice vs TN %d gave %d successes (net %d): %s\r\n",
           GET_REFLECT(vict), force, successes, success, success < 0 ? "reflect succeeded!" : "reflect failed.");

  if (success < 0) {
    success *= -1;

    strlcat(rolls_buf, "Reflection cast roll modifiers: ", sizeof(rolls_buf));
    int tn = target + modify_target_rbuf_magical(vict, rolls_buf, sizeof(rolls_buf));
    success = success_test(success, tn);
    snprintf(ENDOF(rolls_buf), sizeof(rolls_buf) - strlen(rolls_buf), "\r\nGot %d successes on reflection cast.", success);
    act(rolls_buf, TRUE, ch, NULL, NULL, TO_ROLLS);

    send_to_char("You reflect the spell back!\r\n", vict);
    send_to_char("Your spell is reflected back at you!\r\n", ch);
    return TRUE;
  }
  return FALSE;
}

int resist_spell(struct char_data *ch, int spell, int force, int sub)
{
  int skill = 0;

  char rbuf[2000];

  // Select behavior based on spell type and subtype.
  if (sub) {
    skill = GET_ATT(ch, sub);
  } else if (spell == SPELL_CHAOS) {
    skill = GET_INT(ch);
  } else if (spells[spell].physical) {
    skill = GET_BOD(ch);
  } else {
    skill = GET_WIL(ch);
  }
  snprintf(rbuf, sizeof(rbuf), "[Spell resist test for %s: %d skill to start.\r\n", GET_CHAR_NAME(ch), skill);

  // Apply totem modifiers for the resistance test.
  if (GET_TRADITION(ch) == TRAD_SHAMANIC) {
    if (GET_TOTEM(ch) == TOTEM_HORSE && spells[spell].category == GET_TOTEMSPIRIT(ch)) {
      skill--;
      snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), " - Horse shaman vs disapproved spell: -1 skill.\r\n");
    } else if (GET_TOTEM(ch) == TOTEM_LEOPARD && spells[spell].category == ILLUSION) {
      skill--;
      snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), " - Leopard shaman vs illusion: -1 skill.\r\n");
    }
  }

  // Apply adept skill modifiers.
  if (GET_TRADITION(ch) == TRAD_ADEPT) {
    if (GET_POWER(ch, ADEPT_MAGIC_RESISTANCE)) {
      skill += GET_POWER(ch, ADEPT_MAGIC_RESISTANCE);
      snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), " - Adept magic resist: +%d skill.\r\n", GET_POWER(ch, ADEPT_MAGIC_RESISTANCE));
    }

    if (GET_POWER(ch, ADEPT_SPELL_SHROUD) && spells[spell].category == DETECTION) {
      skill += GET_POWER(ch, ADEPT_SPELL_SHROUD);
      snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), " - Adept spell shroud: +%d skill.\r\n", GET_POWER(ch, ADEPT_SPELL_SHROUD));
    }

    if (GET_POWER(ch, ADEPT_TRUE_SIGHT) && spells[spell].category == ILLUSION) {
      skill += GET_POWER(ch, ADEPT_TRUE_SIGHT);
      snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), " - Adept true sight: +%d skill.\r\n", GET_POWER(ch, ADEPT_TRUE_SIGHT));
    }
  }

  if (GET_FOCI(ch) > 0) {
    int max_spell_def = 0;    
    for (int wearslot = 0; wearslot < NUM_WEARS; wearslot++) {
      struct obj_data *eq = GET_EQ(ch, wearslot);
      if (eq
          && GET_OBJ_TYPE(eq) == ITEM_FOCUS
          && GET_FOCUS_TYPE(eq) == FOCI_SPELL_DEFENSE)
      {
        if (focus_is_usable_by_ch(eq, ch) && GET_FOCUS_ACTIVATED(eq)) {
          max_spell_def = MAX(max_spell_def, GET_FOCUS_FORCE(eq));
          snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), " - Found spell defense focus %s (%ld) with rating +%d.\r\n",
                   GET_OBJ_NAME(eq),
                   GET_OBJ_VNUM(eq),
                   GET_FOCUS_FORCE(eq));
        } else {
          snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), " - Skipping spell defense focus %s (%ld): %s, %s\r\n",
                   GET_OBJ_NAME(eq),
                   GET_OBJ_VNUM(eq),
                   !GET_FOCUS_ACTIVATED(eq) ? "^rnot activated^n" : "activated",
                   !focus_is_usable_by_ch(eq, ch) ? "^runusable^n" : "usable"
                  );
        }
      }
    }
    skill += max_spell_def;
    snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), " - Using best spell defense focus for +%d skill.\r\n",
             max_spell_def);
  }

  skill += GET_SDEFENSE(ch);
  int successes = success_test(skill, force);
  snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), "After adding spell defense pool: Total of %d dice vs TN %d: %d hit%s.]",
           skill, force, successes, successes == 1 ? "" : "s");
  act(rbuf, FALSE, ch, 0, 0, TO_ROLLS);
  return successes;
}

void cast_combat_spell(struct char_data *ch, int spell, int force, char *arg)
{
  struct char_data *vict = NULL;
  bool reflected = FALSE;
  int basedamage = 0;
  bool cast_by_npc = IS_NPC(ch);

  two_arguments(arg, buf, buf1);

  if (!*buf)
  {
    send_to_char("What damage level do you wish to cast that spell at?\r\n", ch);
    return;
  }

  for (basedamage = 0; *wound_name[basedamage] != '\n'; basedamage++)
    if (is_abbrev(buf, wound_name[basedamage]))
      break;
  if (basedamage > DEADLY || basedamage == 0) {
    send_to_char(ch, "'%s' is not a valid damage level, please choose between Light, Moderate, Serious and Deadly.\r\n", capitalize(buf));
    return;
  }

  if (*buf1)
    vict = get_char_room_vis(ch, buf1);

  if (!check_spell_victim(ch, vict, spell, buf1)) {
    return;
  }

  if (ch == vict) {
    send_to_char("You can't target yourself with a combat spell!\r\n", ch);
    return;
  }

  if (get_ch_in_room(ch)->peaceful) {
    send_to_char("This room just has a peaceful, easy feeling...\r\n", ch);
    return;
  }

  // Pre-calculate the modifiers to the target (standard modify_target(), altered by spell_bonus()).
  char rbuf[MAX_STRING_LENGTH];
  strlcpy(rbuf, "cast_combat_spell modify_target_rbuf: ", sizeof(rbuf));
  int target_modifiers = modify_target_rbuf_magical(ch, rbuf, sizeof(rbuf));
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

  int skill = GET_SKILL(ch, SKILL_SORCERY) + MIN(GET_SKILL(ch, SKILL_SORCERY), GET_CASTING(ch));
  int success = 0;
  spell_bonus(ch, spell, skill, target_modifiers);
  snprintf(rbuf, sizeof(rbuf), "after spell_bonus, skill = %d, target_modifiers = %d", skill, target_modifiers);
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

  if (skill == -1)
    return;

  if (would_become_killer(ch, vict)) {
    send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
    return;
  }

  struct char_data *temp = vict;

  switch (spell)
  {
  case SPELL_MANABOLT:
    if ((!IS_NPC(ch) && (IS_NPC(vict) && MOB_FLAGGED(vict, MOB_INANIMATE))) || (PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict))) {
      act("You can't affect $N with manabolt.", FALSE, ch, 0, vict, TO_CHAR);
      return;
    }
    SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

    success = success_test(skill, GET_WIL(vict) + target_modifiers);
    snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, GET_WIL(ch), success))) {
      vict = ch;
      ch = temp;
    }
    snprintf(rbuf, sizeof(rbuf), "reflected: %s", reflected ? "yes" : "no");
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    success -= resist_spell(vict, spell, force, 0);
    snprintf(rbuf, sizeof(rbuf), "after spell resist: %d", success);
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    if (success > 0) {
      int dam = convert_damage(stage(success, basedamage));
      if (GET_MENTAL(vict) - (dam * 100) <= 0) {
        act("$n falls to the floor as ^Rblood^n erupts from every pore on $s head.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("^RYour world turns to red as you feel blood flow from every pore on your head.^n\r\n", vict);
      } else if (GET_MENTAL(vict) - (dam * 100) <= 300) {
        act("$n grabs $s head in pain as blood flows from $s ears.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("^rYour head is filled with immense pain as your ears begin to bleed.^n\r\n", vict);
      } else if (GET_MENTAL(vict) - (dam * 100) <= 700) {
        act("$n grabs ahold of $s head in pain.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("^yA sudden flash of pain in your head causes you to reflexively grab it.^n\r\n", vict);
      } else {
        act("$n seems to flinch slightly as blood trickles from $s nose.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("Slight pain fills your mind from an unknown source.\r\n", vict);
      }

      if (IS_NPC(vict) && !IS_NPC(ch))
        GET_LASTHIT(vict) = GET_IDNUM(ch);

      if (damage(ch, vict, dam, TYPE_MANABOLT_OR_STUNBOLT, PHYSICAL) && (reflected || cast_by_npc)) {
        // Vict was killed by their own reflected spell. Stop processing-- we don't want to calculate drain on a nulled struct.
        // Alternatively, we as an NPC just killed someone: bail out in case we're their quest target. Janky fix.
        return;
      }
    } else
      send_to_char(FAILED_CAST, reflected ? vict : ch);
    spell_drain(reflected ? vict : ch, spell, force, basedamage);
    break;
  case SPELL_STUNBOLT:
    if ((!IS_NPC(ch) && IS_NPC(vict) && MOB_FLAGGED(vict, MOB_INANIMATE)) || (PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict))) {
      act("You can't affect $N with stunbolt.", FALSE, ch, 0, vict, TO_CHAR);
      return;
    }
    SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

    success = success_test(skill, GET_WIL(vict) + target_modifiers);
    snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, GET_WIL(ch), success))) {
      vict = ch;
      ch = temp;
    }
    snprintf(rbuf, sizeof(rbuf), "reflected: %s", reflected ? "yes" : "no");
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    success -= resist_spell(vict, spell, force, 0);
    snprintf(rbuf, sizeof(rbuf), "after spell resist: %d", success);
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    if (success > 0) {
      int dam = convert_damage(stage(success, basedamage));
      if (GET_MENTAL(vict) - (dam * 100) <= 0) {
        act("$n reels as if struck with an invisible haymaker.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("^RThe world spins and darkens as a skull-splitting pressure consumes your thoughts.^n\r\n", vict);
      } else if (GET_MENTAL(vict) - (dam * 100) <= 300) {
        act("$n grabs $s head and cringes.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("^rYour head is filled with an unbearable pressure as your vision begins to fade.^n\r\n", vict);
      } else if (GET_MENTAL(vict) - (dam * 100) <= 700) {
        act("$n shakes $s head forcibly as though trying to clear it.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("^yA wave of tiredness comes over you, but seems to clear slightly as you shake your head.^n\r\n", vict);
      } else  {
        act("$n recoils slightly as though hit by an invisible force.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("You mind goes slightly hazy as though you had just been punched.\r\n", vict);
      }
      if (IS_NPC(vict) && !IS_NPC(ch))
        GET_LASTHIT(vict) = GET_IDNUM(ch);
      if (damage(ch, vict, dam, TYPE_MANABOLT_OR_STUNBOLT, MENTAL) && (reflected || cast_by_npc)) {
        // Vict was killed by their own reflected spell. Stop processing-- we don't want to calculate drain on a nulled struct.
        return;
      }
    } else
      send_to_char(FAILED_CAST, reflected ? vict : ch);
    spell_drain(reflected ? vict : ch, spell, force, basedamage);
    break;
  case SPELL_POWERBOLT:
    if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
      act("You have the KILLER flag, so you can't affect $N with powerbolt.", FALSE, ch, 0, vict, TO_CHAR);
      return;
    }
    SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

    success = success_test(skill, GET_BOD(vict) + target_modifiers);
    snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, GET_BOD(ch), success))) {
      vict = ch;
      ch = temp;
    }
    snprintf(rbuf, sizeof(rbuf), "reflected: %s", reflected ? "yes" : "no");
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    success -= resist_spell(vict, spell, force, 0);
    snprintf(rbuf, sizeof(rbuf), "after spell resist: %d", success);
    act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
    if (success > 0) {
      int dam = convert_damage(stage(success, basedamage));
      if (GET_MENTAL(vict) - (dam * 100) <= 0) {
        act("$n screams loudly as $s body is torn asunder by magic.", FALSE, vict, 0, 0, TO_ROOM);
        send_to_char("^RYou begin to feel yourself tearing apart!^n\r\n", vict);
      } else if (GET_MENTAL(vict) - (dam * 100) <= 300) {
        act("$n cries out in pain as $s begins to bleed from nearly every pore on $s body.", FALSE, vict, 0, 0, TO_ROOM);
        send_to_char("^rYou uncontrollably scream as an immense force tears at your body.^n\r\n", vict);
      } else if (GET_MENTAL(vict) - (dam * 100) <= 700) {
        act("$n grabs $s stomach as a trickle of blood comes from $s mouth.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("^yYour torso is filled with a sharp stabbing pain as you cough up some blood.^n\r\n", vict);
      } else {
        act("$n grimaces, obviously afflicted with mild pain.", TRUE, vict, 0, 0, TO_ROOM);
        send_to_char("You feel a dull throb of pain flow through your body.\r\n", vict);
      }
      if (IS_NPC(vict) && !IS_NPC(ch))
        GET_LASTHIT(vict) = GET_IDNUM(ch);
      if (damage(ch, vict, dam, TYPE_POWERBOLT, PHYSICAL) && (reflected || cast_by_npc)) {
        // Vict was killed by their own reflected spell. Stop processing-- we don't want to calculate drain on a nulled struct.
        return;
      }
    } else
      send_to_char(FAILED_CAST, reflected ? vict : ch);
    spell_drain(reflected ? vict : ch, spell, force, basedamage);
    break;
  }
}

void raw_cast_detection_spell(struct char_data *ch, struct char_data *vict, int spell, int force, struct char_data *mob, int ritual_successes)
{
  // Pre-calculate the modifiers to the target (standard modify_target(), altered by spell_bonus()).
  char rbuf[MAX_STRING_LENGTH];
  snprintf(rbuf, sizeof(rbuf), "%scast_detection_spell modify_target_rbuf: ", ritual_successes >= 0 ? "ritual" : "");
  int target_modifiers = modify_target_rbuf_magical(ch, rbuf, sizeof(rbuf));
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

  bool direct_sustain = FALSE;

  int skill = GET_SKILL(ch, SKILL_SORCERY) + MIN(GET_SKILL(ch, SKILL_SORCERY), GET_CASTING(ch));
  int success = 0;
  spell_bonus(ch, spell, skill, target_modifiers);
  snprintf(rbuf, sizeof(rbuf), "after spell_bonus, skill = %d, target_modifiers = %d", skill, target_modifiers);
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
  if (skill == -1)
    return;
  switch (spell)
  {
    case SPELL_MINDLINK:
      {
        // Block mindlinks from ignoring characters without divulging information.
        if (IS_IGNORING(vict, is_blocking_mindlinks_from, ch)) {
          send_to_char("They are already under the influence of a mindlink.\r\n", ch);
          return;
        }

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));
        success = success_test(skill, 4 + target_modifiers);
        snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        for (struct sustain_data *sust = GET_SUSTAINED(ch); sust; sust = sust->next)
          if (sust->spell == SPELL_MINDLINK) {
            send_to_char("You are already under the influence of a mindlink.\r\n", ch);
            return;
          }
        for (struct sustain_data *sust = GET_SUSTAINED(vict); sust; sust = sust->next)
          if (sust->spell == SPELL_MINDLINK) {
            send_to_char("They are already under the influence of a mindlink.\r\n", ch);
            return;
          }
        if (success > 0) {
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
          vict->char_specials.mindlink = ch;
          ch->char_specials.mindlink = vict;

          send_to_char(vict, "(OOC notice: ^c%s^n has cast the Mindlink spell on you, allowing for telepathic communication "
                      "via the ^WTHINK^n command. If you wish to terminate this, you can ##^WBREAK MINDLINK^n, "
                      "or ##^WBLOCK %s^W MINDLINKS^n to prevent new ones from being made.)\r\n",
                      GET_CHAR_NAME(ch), GET_CHAR_NAME(ch));
        } else send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_COMBATSENSE:
      {
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, 4 + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }

        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          send_to_char("The world seems to slow down around you as your sense of your surroundings becomes clearer.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_NIGHTVISION:
      {
        if (has_vision(vict, VISION_LOWLIGHT)) {
          act("$N already has low-light vision.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, 6 + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }
        
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          send_to_char("Your eyes tingle as the shadows around you become clearer.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else {
          send_to_char(FAILED_CAST, ch);
        }
        spell_drain(ch, spell, force, direct_sustain);
      }
      break;
    case SPELL_INFRAVISION:
      {
        if (has_vision(vict, VISION_THERMOGRAPHIC)) {
          act("$N already has thermographic vision.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, 6 + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }
        
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          send_to_char("Your eyes tingle as you begin to see heat signatures around you.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, direct_sustain);
      }
      break;
  }

}

void cast_detection_spell(struct char_data *ch, int spell, int force, char *arg, struct char_data *mob) {
  struct char_data *vict = NULL;
  if (mob)
    vict = mob;
  else if (*arg)
    vict = get_char_room_vis(ch, arg);
  if (!check_spell_victim(ch, vict, spell, arg))
    return;
  if (find_duplicate_spell(ch, vict, spell, 0))
    return;

  raw_cast_detection_spell(ch, vict, spell, force, mob, -1);
}

void raw_cast_health_spell(struct char_data *ch, struct char_data *vict, int spell, int sub, int force, struct char_data *mob, int ritual_successes)
{
  // Pre-calculate the modifiers to the target (standard modify_target(), altered by spell_bonus()).
  char rbuf[MAX_STRING_LENGTH];
  snprintf(rbuf, sizeof(rbuf), "%scast_health_spell modify_target_rbuf: ", ritual_successes >= 0 ? "ritual" : "");
  int target_modifiers = modify_target_rbuf_magical(ch, rbuf, sizeof(rbuf));
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

  bool direct_sustain = FALSE;

  int skill = GET_SKILL(ch, SKILL_SORCERY) + MIN(GET_SKILL(ch, SKILL_SORCERY), GET_CASTING(ch));
  int success = 0;
  int drain = LIGHT;
  spell_bonus(ch, spell, skill, target_modifiers);
  snprintf(rbuf, sizeof(rbuf), "after spell_bonus, skill = %d, target_modifiers = %d", skill, target_modifiers);
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
  int base_target;

  if (skill == -1)
    return;
  bool cyber = TRUE;
  switch (spell) {
    case SPELL_DETOX:
      {
        if (AFF_FLAGGED(vict, AFF_DETOX)) {
          send_to_char(ch, "They're already undergoing detox.\r\n");
          return;
        }

        base_target = 0;
        bool drugged = FALSE;
        for (int i = MIN_DRUG; i < NUM_DRUGS; i++) {
          if (GET_DRUG_STAGE(vict, i) != DRUG_STAGE_UNAFFECTED) {
            base_target = MAX(base_target, drug_types[i].power);
            drugged = TRUE;
          }
        }

        if (!drugged) {
          send_to_char("They aren't affected by any drugs.\r\n", ch);
          return;
        }
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, base_target + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }

        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          send_to_char("You notice the effects of the drugs suddenly wear off.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_STABILIZE:
      {
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          // Removing wound age modifier because time() can be seconds OR milliseconds depending on platform.
          // int wound_age_modifier = ((GET_LAST_DAMAGETIME(vict) - time(0)) / SECS_PER_MUD_HOUR);
          success = success_test(skill, 4 /* + wound_age_modifier */ + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }
        
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0 && force >= (GET_PHYSICAL(vict) <= 0 ? -(GET_PHYSICAL(vict) / 100) : 50)) {
          send_to_char("Your condition stabilizes, you manage to grab a thin hold on life.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_RESISTPAIN:
      {
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, 4 + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }

        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (GET_PHYSICAL(vict) <= 0)
          drain = DEADLY;
        else if (GET_PHYSICAL(vict) <= 300)
          drain = SERIOUS;
        else if (GET_PHYSICAL(vict) <= 700)
          drain = MODERATE;
        else if (GET_PHYSICAL(vict) == GET_MAX_PHYSICAL(vict)) {
          send_to_char("You can only cast that on injured victims.\r\n", ch);
          return;
        }
        if (success > 0 && !AFF_FLAGGED(ch, AFF_RESISTPAIN)) {
          send_to_char("Your pain begins to fade.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
          vict->points.resistpain = MIN(force, success) * 100;
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, drain, direct_sustain);
      }
      break;
    case SPELL_HEALTHYGLOW:
      {
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, 4 + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }

        snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          send_to_char("You begin to feel healthier and more attractive.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_TREAT:
      if (!AFF_FLAGGED(vict, AFF_DAMAGED)) {
        send_to_char("They are beyond the help of this spell.\r\n", ch);
        return;
      }
      // fall through
    case SPELL_HEAL:
      {
        // House rule: don't limit heals if the victim is still mortally wounded.
        if (AFF_FLAGGED(vict, AFF_HEALED) && GET_PHYSICAL(vict) >= 100) {
          send_to_char(ch, "%s has been healed too recently for this spell.\r\n", GET_NAME(vict));
          return;
        }

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (GET_PHYSICAL(vict) == GET_MAX_PHYSICAL(vict)) {
          if (vict == ch) {
            act("The spell fizzles-- $N are already at full health.", FALSE, ch, 0, vict, TO_CHAR);
          } else {
            act("The spell fizzles-- $N is already at full health.", FALSE, ch, 0, vict, TO_CHAR);
          }
        } else {
          if (ritual_successes >= 0) {
            success = ritual_successes;
            snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
          } else {
            success = MIN(force, success_test(skill, 10 - (int)(GET_ESS(vict) / 100) + target_modifiers + (int)(GET_INDEX(ch) / 200)));
            snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
          }

          act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

          // For code reasons, the number of successes is capped at the number of boxes of damage they've taken.
          int boxes_healed = MIN((GET_MAX_PHYSICAL(vict) - GET_PHYSICAL(vict) + 99) / 100, success);

          if (GET_PHYSICAL(vict) <= 0)
            drain = DEADLY;
          else if (GET_PHYSICAL(vict) <= 300)
            drain = SERIOUS;
          else if (GET_PHYSICAL(vict) <= 700)
            drain = MODERATE;

          if (success < 1) {
            send_to_char(FAILED_CAST, ch);
          } else {
            send_to_char("A warm feeling floods your body.\r\n", vict);
            act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
            direct_sustain = create_sustained(ch, vict, spell, force, 0, boxes_healed, drain);
            update_pos(vict);
            if (!IS_NPC(vict) && GET_POS(vict) > POS_MORTALLYW)
              AFF_FLAGS(vict).SetBit(AFF_HEALED);
          }
        }

        spell_drain(ch, spell, force, drain, direct_sustain);
      }
      break;
    case SPELL_INCREF1:
    case SPELL_INCREF2:
    case SPELL_INCREF3:
      {
        {
          int int_with_just_bioware = GET_REAL_INT(vict);
          int qui_with_just_bioware = GET_REAL_QUI(vict);
          int rea_from_bioware = 0;
          int initiative_dice_with_just_bioware = 0;

          if (!check_spell_victim(ch, vict, spell, arg))
            return;

          for (struct obj_data *bioware = vict->bioware; bioware; bioware = bioware->next_content)
          {
            // Skip deactivated adrenal pumps.
            if (GET_BIOWARE_TYPE(bioware) == BIO_ADRENALPUMP && GET_OBJ_VAL(bioware, 5) <= 0)
              continue;

            // Apply the int penalty from an activated pain editor.
            if (GET_BIOWARE_TYPE(bioware) == BIO_PAINEDITOR && GET_OBJ_VAL(bioware, 3))
              int_with_just_bioware -= 1;

            // Add any miscellaneous affects to your int / qui / dice.
            for (int j = 0; j < MAX_OBJ_AFFECT; j++) {
              if (bioware->affected[j].location == APPLY_INT) {
                int_with_just_bioware += bioware->affected[j].modifier;
              }
              else if (bioware->affected[j].location == APPLY_QUI) {
                qui_with_just_bioware += bioware->affected[j].modifier;
              }
              else if (bioware->affected[j].location == APPLY_REA) {
                rea_from_bioware += bioware->affected[j].modifier;
              }
              else if (bioware->affected[j].location == APPLY_INITIATIVE_DICE) {
                initiative_dice_with_just_bioware += bioware->affected[j].modifier;
              }
            }
          }

          /*
          send_to_char(ch, "iwjb %d vs %d, qwjb %d vs %d, dwjb %d vs %d\r\n",
                      int_with_just_bioware, GET_INT(vict),
                      qui_with_just_bioware, GET_QUI(vict),
                      initiative_dice_with_just_bioware, GET_INIT_DICE(vict)
                    );
          */

          // If the numbers don't match exactly, refuse to cast.
          if (((((int_with_just_bioware + qui_with_just_bioware) / 2) + rea_from_bioware) != GET_REA(vict))
              || (initiative_dice_with_just_bioware != GET_INIT_DICE(vict)))
          {
            if (ch == vict) {
              send_to_char(ch, "Your reflexes have already been modified, so the increased reflexes spell won't work for you.\r\n");
            } else {
              act("$N's reflexes have already been modified, so you can't cast that spell on $M.", FALSE, ch, 0, vict, TO_CHAR);
            }
            return;
          }
        }
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, GET_REA(vict) + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }

        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          send_to_char("The world slows down around you.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_INCREA:
      sub = REA;
      // fall through
    case SPELL_DECATTR:
    case SPELL_DECCYATTR:
    case SPELL_INCATTR:
    case SPELL_INCCYATTR:
      {
        if (!check_spell_victim(ch, vict, spell, arg))
          return;

        if ((spell == SPELL_DECATTR || spell == SPELL_DECCYATTR) && would_become_killer(ch, vict)) {
          send_to_char("Casting Decrease Attribute spells is a hostile act! Both you and your target must be toggled PK for that. Alternatively, go to an arena.\r\n", ch);
          return;
        }

        if (GET_SUSTAINED(vict)) {
          for (struct sustain_data *sus = GET_SUSTAINED(vict); sus; sus = sus->next) {
            /*  Q: Can you cast Decrease Attribute, followed by Increase Attribute (which is easier because the attribute TN is smaller),
                  then un-sustain the Decrease Attribute, allowing you to have a higher Attribute than you’d have without having
                  Decreased it? How about changing your Reaction after an Increased Reflexes spell?
                A: No. Only one attribute-affecting health spell can be used to modify an attribute at a time.

                Sources:
                - https://www.shadowrunrpg.com/resources/sr3faq.html
                - http://www.shadowruntabletop.com/game-resources/shadowrun-third-edition-faq/
            */
            // Skip over caster records.
            if (sus->is_caster_record)
              continue;

            if (sus->subtype == sub) {
              switch (sus->spell) {
                case SPELL_INCATTR:
                case SPELL_INCCYATTR:
                  if (spell == SPELL_DECATTR || spell == SPELL_DECCYATTR) {
                    send_to_char(ch, "You can't cast a decrease-attribute spell on someone who is affected by an increase spell for that attribute.\r\n");
                    return;
                  }
                  // fall through
                case SPELL_DECATTR:
                case SPELL_DECCYATTR:
  #ifdef DIES_IRAE
                  send_to_char(ch, "%s is already affected by a similar spell.\r\n", GET_CHAR_NAME(vict));
                  return;
  #else
                  target_modifiers += MAX(1, MIN(sus->force, sus->success) / TN_INCREASE_DIVISOR_FOR_ATTRIBUTE_SPELL_STACKING);
  #endif
                  break;
              }
            }

            if (spell == SPELL_INCREA && (sus->spell == SPELL_INCREF1 || sus->spell == SPELL_INCREF2 || sus->spell == SPELL_INCREF3)) {
  #ifdef DIES_IRAE
              send_to_char(ch, "%s's reflexes have already been modified, so this spell can't take effect.\r\n", GET_CHAR_NAME(vict));
              return;
  #else
              target_modifiers += MAX(1, MIN(sus->force, sus->success) / TN_INCREASE_DIVISOR_FOR_ATTRIBUTE_SPELL_STACKING);
  #endif
            }
          }
        }

        if (GET_ATT(vict, sub) != GET_REAL_ATT(vict, sub)) {
          if (GET_TRADITION(vict) == TRAD_ADEPT && sub < CHA) {
            switch (sub) {
              case BOD:
                if (BOOST(vict)[BOD][0] || GET_POWER(vict, ADEPT_IMPROVED_BOD))
                  cyber = false;
                break;
              case QUI:
                if (BOOST(vict)[QUI][0] || GET_POWER(vict, ADEPT_IMPROVED_QUI))
                  cyber = false;
                break;
              case STR:
                if (BOOST(vict)[STR][0] || GET_POWER(vict, ADEPT_IMPROVED_STR))
                  cyber = false;
                break;
            }
          }
  #ifndef DIES_IRAE  // note: if NOT def
          else if (GET_SUSTAINED(vict)) {
            for (struct sustain_data *sus = GET_SUSTAINED(vict); sus; sus = sus->next) {
              // Prevent you from having the CYBER flag set if your modification is from another spell.
              if (sus->is_caster_record == FALSE && (sus->spell == SPELL_INCATTR || sus->spell == SPELL_DECATTR) && sus->subtype == sub) {
                cyber = false;
                break;
              }
            }
          }
  #endif
          if (cyber && (spell == SPELL_DECATTR || spell == SPELL_INCATTR || spell == SPELL_INCREA)) {
            if (vict == ch) {
              send_to_char(ch, "Your %s has been modified by technological means and is immune to this spell.\r\n", attributes[sub]);
            } else {
              snprintf(buf, sizeof(buf), "$N's %s has been modified by technological means and is immune to this spell.\r\n", attributes[sub]);
              act(buf, TRUE, ch, 0, vict, TO_CHAR);
            }
            return;
          }
        }

        if ((spell == SPELL_DECCYATTR || spell == SPELL_INCCYATTR) && (!cyber || GET_ATT(vict, sub) == GET_REAL_ATT(vict, sub))) {
          if (vict == ch) {
            send_to_char(ch, "Your %s has not been modified by technological means and is immune to this spell.\r\n", attributes[sub]);
          } else {
            snprintf(buf, sizeof(buf), "$N's %s has not been modified by technological means and is immune to this spell.\r\n", attributes[sub]);
            act(buf, TRUE, ch, 0, vict, TO_CHAR);
          }
          return;
        }

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));
        int target = target_modifiers;
        if (spell == SPELL_INCREA)
          target += GET_REA(vict);
        else if (spell == SPELL_INCATTR || spell == SPELL_INCCYATTR)
          target += GET_ATT(vict, sub);
        else
          target += 10 - (GET_ESS(vict) / 100);

        if (ritual_successes >= 0) {
          success = ritual_successes;
        } else {
          success = success_test(skill, target);

          if (spell == SPELL_DECATTR || spell == SPELL_DECCYATTR) {
            success -= resist_spell(vict, spell, force, sub);
          }
        }
        
        if (spell == SPELL_DECATTR || spell == SPELL_DECCYATTR) {
          // Limiter code: We cannot apply decrease-attribute spells that would send the target into negatives.
          int att_limit = GET_ATT(vict, sub) - 1;
          if (success > 2 * att_limit || force > att_limit) {
            success = MIN(success, 2 * att_limit);
            force = MIN(force, att_limit);
            snprintf(rbuf, sizeof(rbuf), "att limit: successes now %d, force now %d", success, force);
            act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

            if (success <= 0 || force <= 0) {
              send_to_char(ch, "%s's %s is already at the minimum.\r\n", capitalize(GET_CHAR_NAME(vict)), attributes[sub]);
              return;
            }
          }
        }

        snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

        if (success > 1) {
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          send_to_char("You feel your body tingle.\r\n", vict);
          direct_sustain = create_sustained(ch, vict, spell, force, sub, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
  }
}

void cast_health_spell(struct char_data *ch, int spell, int sub, int force, char *arg, struct char_data *mob) {
  struct char_data *vict = NULL;
  if (mob)
    vict = mob;
  else if (*arg)
    vict = get_char_room_vis(ch, arg);
  if (!check_spell_victim(ch, vict, spell, arg))
    return;
  if (find_duplicate_spell(ch, vict, spell, sub))
    return;

  raw_cast_health_spell(ch, vict, spell, sub, force, mob, -1);
}

void raw_cast_illusion_spell(struct char_data *ch, struct char_data *vict, int spell, int force, struct char_data *mob, int ritual_successes)
{
  bool reflected = FALSE;
  bool direct_sustain = FALSE;

  // Pre-calculate the modifiers to the target (standard modify_target(), altered by spell_bonus()).
  char rbuf[MAX_STRING_LENGTH];
  strlcpy(rbuf, "cast_illusion_spell modify_target_rbuf: ", sizeof(rbuf));
  int target_modifiers = modify_target_rbuf_magical(ch, rbuf, sizeof(rbuf));
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

  int skill = GET_SKILL(ch, SKILL_SORCERY) + MIN(GET_SKILL(ch, SKILL_SORCERY), GET_CASTING(ch));
  int success = 0;
  spell_bonus(ch, spell, skill, target_modifiers);
  snprintf(rbuf, sizeof(rbuf), "after spell_bonus, skill = %d, target_modifiers = %d", skill, target_modifiers);
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
  if (skill == -1)
    return;
  struct char_data *temp = vict;
  switch (spell) {
    case SPELL_CONFUSION:
    case SPELL_CHAOS:
      {
        if (!check_spell_victim(ch, vict, spell, arg))
          return;

        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!IS_NPC(ch) && !IS_NPC(vict) && PLR_FLAGGED(ch, PLR_KILLER)) {
          act("You have the KILLER flag, so you can't affect $N with a mind-altering spell.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        success = success_test(skill, (spell == SPELL_CONFUSION ? GET_WIL(vict) : GET_INT(vict)) + target_modifiers);
        snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, (spell == SPELL_CONFUSION ? GET_WIL(ch) : GET_INT(ch)), success))) {
          vict = ch;
          ch = temp;
        }
        success -= resist_spell(vict, spell, force, 0);
        snprintf(rbuf, sizeof(rbuf), "after spell resist: %d", success);
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          send_to_char("Coherent thought is suddenly a foreign concept.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, reflected ? vict : ch);
        spell_drain(reflected ? vict : ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_INVIS:
    case SPELL_IMP_INVIS:
      {
        if (!check_spell_victim(ch, vict, spell, arg))
          return;

        // Anti-cheese: No having a baller spell on yourself, then casting and releasing a weak one to reset your invis resistance table.
        for (struct sustain_data *sust = GET_SUSTAINED(vict); sust; sust = sust->next) {
          if (!sust->is_caster_record && (sust->spell == SPELL_IMP_INVIS || sust->spell == SPELL_INVIS)) {
            send_to_char("They're already invisible.\r\n", ch);
            return;
          }
        }

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, 4 + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }
        
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          act("You blink and suddenly $n is gone!", TRUE, vict, 0, 0, TO_ROOM);
          send_to_char("You feel your body tingle.\r\n", vict);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
          for (struct char_data *viewer = ch->in_veh ? ch->in_veh->people : ch->in_room->people; viewer; viewer = (ch->in_veh ? viewer->next_in_veh : viewer->next_in_room)) {
            // You get to immediately try to break the invis.
            can_see_through_invis(viewer, vict);
          }
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_STEALTH:
      {
        if (!check_spell_victim(ch, vict, spell, arg))
          return;

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
          snprintf(rbuf, sizeof(rbuf), "ritual successes: %d", success);
        } else {
          success = success_test(skill, 4 + target_modifiers);
          snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
        }
        
        act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
        if (success > 0) {
          act("You successfully sustain that spell on $n.", FALSE, vict, 0, ch, TO_VICT);
          send_to_char("Your every move becomes silent.\r\n", vict);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_SILENCE:
    {
      WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));
      success = success_test(skill, 4 + target_modifiers);
      snprintf(rbuf, sizeof(rbuf), "successes: %d", success);
      act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);
      if (success > 0) {
        act("The room falls silent.", FALSE, ch, 0, 0, TO_ROOM);
        act("The room falls silent.", FALSE, ch, 0, 0, TO_CHAR);
        direct_sustain = create_sustained(ch, ch, spell, force, 0, success, spells[spell].draindamage);
      } else
        send_to_char(FAILED_CAST, ch);
      spell_drain(ch, spell, force, 0, direct_sustain);
    }
      break;
  }
}

void cast_illusion_spell(struct char_data *ch, int spell, int force, char *arg, struct char_data *mob) {
  struct char_data *vict = NULL;
  if (mob)
    vict = mob;
  else if (*arg)
    vict = get_char_room_vis(ch, arg);
  if (find_duplicate_spell(ch, vict, spell, 0))
    return;

  raw_cast_illusion_spell(ch, vict, spell, force, NULL, -1);
}

void raw_cast_manipulation_spell(struct char_data *ch, struct char_data *vict, int spell, int force, struct char_data *mob, int ritual_successes, int basedamage)
{
  bool reflected = FALSE;
  bool cast_by_npc = IS_NPC(ch);
  bool direct_sustain = FALSE;
  
  if (find_duplicate_spell(ch, vict, spell, 0))
    return;

  // Pre-calculate the modifiers to the target (standard modify_target(), altered by spell_bonus()).
  char rbuf[MAX_STRING_LENGTH];
  strlcpy(rbuf, "cast_manipulation_spell modify_target_rbuf: ", sizeof(rbuf));
  int target_modifiers = modify_target_rbuf_magical(ch, rbuf, sizeof(rbuf));
  act(rbuf, TRUE, ch, NULL, NULL, TO_ROLLS);

  int success = 0;
  int skill;
  if (IS_ANY_ELEMENTAL(ch) || IS_SPIRIT(ch)) {
    skill = GET_LEVEL(ch);
  } else {
    skill = GET_SKILL(ch, SKILL_SORCERY) + MIN(GET_SKILL(ch, SKILL_SORCERY), GET_CASTING(ch));
    spell_bonus(ch, spell, skill, target_modifiers);
  }

  if (skill == -1)
    return;
  struct char_data *temp = vict;

  switch (spell) {
    case SPELL_ARMOR:
      {
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
        } else {
          success = success_test(skill, 6 + target_modifiers);
        }
        
        if (success > 0) {
          send_to_char("You feel your body tingle.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_POLTERGEIST:
      {
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));
        success = success_test(skill, 4 + target_modifiers);
        if (success > 0) {
          act("An invisible wind begins to spin small objects around the area!", FALSE, ch, 0, 0, TO_ROOM);
          act("An invisible wind begins to spin small objects around the area!", FALSE, ch, 0, 0, TO_CHAR);
          direct_sustain = create_sustained(ch, ch, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_LIGHT:
      {
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));
        success = success_test(skill, 4 + target_modifiers);
        if (success > 0) {
          act("Light radiates from $n, illuminating the area!", FALSE, ch, 0, 0, TO_ROOM);
          act("The area brightens as your light spell takes affect!", FALSE, ch, 0, 0, TO_CHAR);
          direct_sustain = create_sustained(ch, ch, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_ICESHEET:
      {
        if (!ch->in_room) {
          send_to_char("You can't create ice in here!\r\n", ch);
          return;
        }
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));
        success = success_test(skill, 4 + target_modifiers);
        if (success > 0) {
          ch->in_room->icesheet[0] = (int)(3.14 * ((GET_MAG(ch) * GET_MAG(ch)) / 10000));
          ch->in_room->icesheet[1] = force + MIN(force, success / 2);
          act("The floor is suddenly covered in ice!", FALSE, ch, 0, 0, TO_ROOM);
          act("The floor is suddenly covered in ice!", FALSE, ch, 0, 0, TO_CHAR);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0);
      }
      break;
    case SPELL_IGNITE:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (ch == vict) {
          send_to_char("You can't target yourself with a damaging manipulation spell!\r\n", ch);
          return;
        }
        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with ignite.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

        success = success_test(skill, 4 + target_modifiers);
        if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, 4, success))) {
          vict = ch;
          ch = temp;
        }
        success -= resist_spell(vict, spell, force, 0);
        success -= GET_BOD(vict) / 2;

        if (success > 0) {
          send_to_char("You feel the room temperature sharply rise.\r\n", vict);
          act("You succeed in raising the body temperature of $N to dangerous levels.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, MAX(1, 10 / MIN(force, success)));
          if (!FIGHTING(vict) && vict != ch && AWAKE(vict))
            set_fighting(vict, ch);
          if (IS_NPC(vict) && !IS_NPC(ch))
            GET_LASTHIT(vict) = GET_IDNUM(ch);
        } else {
          send_to_char("You feel your body heat slightly then return to normal.\r\n", vict);
          send_to_char("You fail to generate enough heat in your target.\r\n", reflected ? vict : ch);
        }
        spell_drain(reflected ? vict : ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_SHADOW:
      {
        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));
        success = success_test(skill, 4 + target_modifiers);
        if (success > 0) {
          act("Dark shadows fall over the area.", FALSE, ch, 0, 0, TO_ROOM);
          act("Dark shadows fall over the area as your spell takes affect.", FALSE, ch, 0, 0, TO_CHAR);
          direct_sustain = create_sustained(ch, ch, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, 0, direct_sustain);
      }
      break;
    case SPELL_CLOUT:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!AWAKE(vict))
          target_modifiers -= 2;
        else {
          // Dodge test: You must be awake.
          success -= success_test(GET_DODGE(vict) + GET_POWER(vict, ADEPT_SIDESTEP), 4 + damage_modifier(vict, buf, sizeof(buf)));
        }
        success += success_test(skill, 4 + target_modifiers);

        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with clout.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

        send_to_char("You feel a rush of air head towards you!\r\n", vict);

        if (success <= 0) {
          act("Your clout spell harmlessly disperses as $n dodges it.", FALSE, vict, 0, ch, TO_VICT);
          send_to_char("You easily dodge it!\r\n", vict);
          act("$n dodges out of the way of unseen force.", TRUE, vict, 0, ch, TO_NOTVICT);
        } else {
          success -= success_test(GET_BOD(vict) + GET_BODY_POOL(vict), force - GET_IMPACT(vict));
          int dam = convert_damage(stage(success, basedamage));
          if (!AWAKE(vict)) {
            act("$n's body recoils as though hit.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel a dull thud in the back of your mind.\r\n", vict);
          } else if (dam >= convert_damage(DEADLY)) {
            act("$n is thrown to the ground from an immense invisible force.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("It slams into you with the force of a freight train, knocking you to the ground.\r\n", vict);
          } else if (dam >= convert_damage(SERIOUS)) {
            act("$n stumbles backwards, almost losing $s footing, as $e is hit by an invisible force.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("You stumble backwards, feeling groggy as the air slams into you at full force.\r\n", vict);
          } else if (dam >= convert_damage(MODERATE)) {
            act("$n steps back, and shakes $s head to clear it.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("You step back as the force hits you, feeling a little worse for wear.\r\n", vict);
          } else if (dam >= convert_damage(LIGHT)) {
            act("$n recoils, as if from a light punch.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel as though a fist strikes you across the face.\r\n", vict);
          } else {
            send_to_char("It rushes past you, not causing any damage.\r\n", vict);
            act("$n doesn't seem hurt by your clout spell.", FALSE, vict, 0, ch, TO_VICT);
          }
          if (!damage(ch, vict, dam, TYPE_MANIPULATION_SPELL, MENTAL)) {
            // We only care about updating last_hit for non-dead characters.
            if (IS_NPC(vict) && !IS_NPC(ch))
              GET_LASTHIT(vict) = GET_IDNUM(ch);
          }
          else if (cast_by_npc) {
            // Janky crash avoidance: If we killed our target and we're an NPC, bail out immediately.
            return;
          }
        }
        spell_drain(ch, spell, force, basedamage);
      }
      break;
    case SPELL_FLAMETHROWER:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!AWAKE(vict))
          target_modifiers -= 2;
        else
          success -= success_test(GET_DODGE(vict) + GET_POWER(vict, ADEPT_SIDESTEP), 4 + damage_modifier(vict, buf, sizeof(buf)));
        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with flamethrower.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

        act("$n's hands seem to spontaneously combust as $e directs a stream of flame at $N!", FALSE, ch, 0, vict, TO_ROOM);

        success += success_test(skill, 4 + target_modifiers);
        if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, 4, success))) {
          vict = ch;
          ch = temp;
        }
        if (success <= 0) {
          act("$n dodges the flames, which disperse as they past $m.", FALSE, vict, 0, 0, TO_ROOM);
          send_to_char("You easily dodge the flames!\r\n", vict);
        } else {
          bool is_nbc_immune = is_ch_immune_to_nbc(vict);

          success -= success_test(GET_BOD(vict) + GET_BODY_POOL(vict) + GET_POWER(vict, ADEPT_TEMPERATURE_TOLERANCE), force - (GET_IMPACT(vict) / 2));
          int dam = convert_damage(stage(success, basedamage));

          if (is_nbc_immune)
            dam = 0;

          if (!AWAKE(vict)) {
            act("$n spasms as the flames hit $m.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel a slight burning sensation in the back of your mind.\r\n", vict);
          } else if (dam >= convert_damage(DEADLY)) {
            act("$n is hit full force by the intense flames causing $m to fall to the ground, gurgling.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("The flames burn intensely around you, filling your every moment with hideous pain.\r\n", vict);
          } else if (dam >= convert_damage(SERIOUS)) {
            act("$n screams as the flames impact $s body, horribly burning $m.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("The flames crash into you, causing you great pain as they horribly burn you.\r\n", vict);
          } else if (dam >= convert_damage(MODERATE)) {
            act("$n cringes as the flames hit, slapping at the spots where the flame continues to burn.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("As the flames hit you quickly pat at the spots that continue to burn, causing searing pain.\r\n", vict);
          } else if (dam >= convert_damage(LIGHT)) {
            act("The flames burst around $m, causing only minor burns.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("The flames burst around you causing you slight pain as it burns some of your hair.\r\n", vict);
          } else {
            act("The flames impact $m, but disperse on impact.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char(vict, "The flames rapidly disperse around you%s.\r\n",
                         is_nbc_immune ? "r NBC protections" : ", causing only mild discomfort");
          }

          if (dam > 0) {
            if ((IS_NPC(ch) && number(0, GET_MAG(ch) / 500)) || IS_NPC(vict)) {
              damage_equip(ch, vict, force, TYPE_FIRE);
            }

            if (!damage(ch, vict, dam, TYPE_MANIPULATION_SPELL, PHYSICAL)) {
              if (number(0, 8) <= basedamage + 1) {
                act("^RThe flames continue to burn around $m!^N", FALSE, vict, 0, 0, TO_ROOM);
                send_to_char("^RYou continue to burn!\r\n", vict);
                int rolled_fire_duration = srdice() + 1;
                GET_CHAR_FIRE_DURATION(vict) = MIN(force, rolled_fire_duration);
                GET_CHAR_FIRE_BONUS_DAMAGE(vict) = (int) (force / 6);
                GET_CHAR_FIRE_CAUSED_BY_PC(vict) = !IS_NPC(ch);
              }

              if (IS_NPC(vict) && !IS_NPC(ch))
                GET_LASTHIT(vict) = GET_IDNUM(ch);
            }
            else if (reflected || cast_by_npc) {
              // Janky crash avoidance: If we killed our target and we're an NPC, bail out immediately.
              return;
            }
          }
        }
        spell_drain(reflected ? vict : ch, spell, force, basedamage);
      }
      break;
    case SPELL_ACIDSTREAM:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!AWAKE(vict))
          target_modifiers -= 2;
        else
          success -= success_test(GET_DODGE(vict) + GET_POWER(vict, ADEPT_SIDESTEP), 4 + damage_modifier(vict, buf, sizeof(buf)));

        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with acid stream.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;
        act("Dark clouds form around $n moments before it condenses into a dark sludge and flies towards $N!", FALSE, ch, 0, vict, TO_ROOM);

        // asdf todo no effect if opponent is wearing full body protective gear per sr3 p196
        // also ignore acid +tn if they have an internal air supply
        // and set fighting or at least alarm for anyone casting a manip spell, hit or not, because it's fully visible

        success += success_test(skill, 4 + target_modifiers);
        // Known bug: Adept sidestep and the defense test don't reply to the reflected spell.
        if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, 4, success))) {
          vict = ch;
          ch = temp;
        }
        if (success <= 0) {
          act("$n dodges the acid, which evaporates as it passes $m.", FALSE, vict, 0, 0, TO_ROOM);
          send_to_char("You easily dodge the acid!\r\n", vict);
        } else {
          bool is_nbc_immune = is_ch_immune_to_nbc(vict);

          success -= success_test(GET_BOD(vict) + GET_BODY_POOL(vict), force - (GET_IMPACT(vict) / 2));
          int dam = convert_damage(stage(success, basedamage));

          if (is_nbc_immune)
            dam = 0;

          if (!AWAKE(vict)) {
            act("$n spasms as the acid hits $m.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel a slight burning sensation in the back of your mind.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 0) {
            act("As the acid hits $n $e falls to the ground twitching and screaming as $s body smokes.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("The fumes from the acid burning through your body fill your lungs, burning you from the inside out.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 300) {
            act("The acid hits $n, $e cries out in pain as trails of smoke come from $s body.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("The acid impacts you with a great force, causing you to step back as it burns through your skin.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 700) {
            act("$n cringes as the acid hits.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("The acid begins to burn your skin as it hits you, causing a bit of pain.\r\n", vict);
          } else if (dam > 0) {
            act("$n is splashed by the acid, causing nothing but mild irritation.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("The acid splashes against you causing a mild burning sensation.\r\n", vict);
          } else {
            act("The acid splashes on $n, but $e doesn't seem to flinch.", FALSE, vict, 0, ch, TO_ROOM);
            send_to_char(vict, "You are splashed by the acid, but %s.\r\n",
                         is_nbc_immune ? "it just rolls off your chem-sealed suit" : "it causes nothing more than a moment's irritation");
          }

          if ((IS_NPC(ch) && number(0, GET_MAG(ch) / 500)) || IS_NPC(vict)) {
            damage_equip(ch, vict, force, TYPE_ACID);
          }

          if (!is_nbc_immune) {
            send_to_char("^rA cloud of choking acid fog rises up around you, making every breath a struggle!^n\r\n", vict);
            AFF_FLAGS(vict).SetBit(AFF_ACID);
          }

          if (!damage(ch, vict, dam, TYPE_MANIPULATION_SPELL, PHYSICAL)) {
            if (IS_NPC(vict) && !IS_NPC(ch))
              GET_LASTHIT(vict) = GET_IDNUM(ch);
          }
          else if (reflected || cast_by_npc) {
            // Janky crash avoidance: If we killed our target and we're an NPC, bail out immediately.
            return;
          }
        }
        spell_drain(reflected ? vict : ch, spell, force, basedamage);
      }
      break;
    case SPELL_LIGHTNINGBOLT:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!AWAKE(vict))
          target_modifiers -= 2;
        else {
          // NOTE: Added sidestep here. Not sure if you should be able to sidestep lightning, but if you can dodge it in the first place...
          success -= success_test(GET_DODGE(vict) + GET_POWER(vict, ADEPT_SIDESTEP), 4 + damage_modifier(vict, buf, sizeof(buf)));
        }
        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with lightning bolt.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;
        act("Lightning bursts forth from $n and heads directly towards $N!", FALSE, ch, 0, vict, TO_ROOM);

        success += success_test(skill, 4 + target_modifiers);
        // Known bug: Defense test does not apply to reflected spell.
        if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, 4, success))) {
          vict = ch;
          ch = temp;
        }
        if (success <= 0) {
          act("$n easily dodges it, and it vanishes to nothing.", FALSE, vict, 0, 0, TO_ROOM);
          send_to_char("You easily dodge it!\r\n", vict);
        } else {
          success -= success_test(GET_BOD(vict) + GET_BODY_POOL(vict), force - (GET_IMPACT(vict) / 2));
          int dam = convert_damage(stage(success, basedamage));
          if (!AWAKE(vict)) {
            act("$n's body goes into convulsions as the lightning flows through it.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel a slight burning sensation in the back of your mind.\r\n", vict);
          } else if (dam >= convert_damage(DEADLY)) {
            act("$n is propelled backwards by the force of the lightning bolt, $s body smoking as it lands, not a sign of life from it.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel your body begin to spasm as the huge charge of electricity fries your nervous system.\r\n", vict);
          } else if (dam >= convert_damage(SERIOUS)) {
            act("$n is almost lifted in the air by the lightning, spasms filling $s body, as a thin trail of smoke rises from $m.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("Your body is filled with pain as the lightning hits you, your limbs going into an uncontrollable seizure.\r\n", vict);
          } else if (dam >= convert_damage(MODERATE)) {
            act("$n spasms as the lightning hits $m, $s body wracked with spasms as the lightning dissipates.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("Pain flashes through your body as the lightning hits, your body wracked with several serious spasms.\r\n", vict);
          } else if (dam >= convert_damage(LIGHT)) {
            act("$n visibly recoils as the lightning hits, but otherwise seems fine.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You recoil as the lightning hits you, your mind going fuzzy for a moment.\r\n", vict);
          } else {
            act("The lightning hits $n, but seems to be easily absorbed.", FALSE, vict, 0, ch, TO_ROOM);
            send_to_char("Your body absorbs the lightning without harm.\r\n", vict);
          }

          // Lightning cascades to all electronic/computerized items worn (50% chance of damage for each).
          if ((IS_NPC(ch) && number(0, GET_MAG(ch) / 500)) || IS_NPC(vict)) {
            for (int i = 0; i < NUM_WEARS; i++) {
              struct obj_data *eq = GET_EQ(vict, i);

              if (!number(0, 1) || !eq)
                continue;

              if (GET_OBJ_TYPE(eq) == ITEM_CUSTOM_DECK || GET_OBJ_TYPE(eq) == ITEM_CYBERDECK) {
                send_to_char(vict, "^rThe lightning arcs dangerously close to %s^r!^n Better take it off when fighting.\r\n", decapitalize_a_an(eq));
                continue;
              }

              if (GET_OBJ_MATERIAL(eq) == MATERIAL_ELECTRONICS || GET_OBJ_MATERIAL(eq) == MATERIAL_COMPUTERS) {
                damage_obj(vict, eq, force, DAMOBJ_LIGHTNING);
              }
            }
          }

          if (!damage(ch, vict, dam, TYPE_MANIPULATION_SPELL, PHYSICAL)) {
            if (IS_NPC(vict) && !IS_NPC(ch))
              GET_LASTHIT(vict) = GET_IDNUM(ch);
          }
          else if (reflected || cast_by_npc) {
            // Janky crash avoidance: If we killed our target and we're an NPC, bail out immediately.
            return;
          }
        }
        spell_drain(reflected ? vict : ch, spell, force, basedamage);
      }
      break;
    case SPELL_LASER:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!AWAKE(vict))
          target_modifiers -= 2;
        else {
          // NOTE: Added sidestep here. Not sure if you should be able to sidestep lightning, but if you can dodge it in the first place...
          success -= success_test(GET_DODGE(vict) + GET_POWER(vict, ADEPT_SIDESTEP), 4 + damage_modifier(vict, buf, sizeof(buf)));
        }
        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with your laser.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;
        act("A thin laser beam is emitted from $n and heads directly towards $N!", FALSE, ch, 0, vict, TO_ROOM);

        success += success_test(skill, 4 + target_modifiers);
        // Known bug: Defense test does not apply when reflected.
        if (success > 0 && GET_REFLECT(vict) && (reflected = reflect_spell(ch, vict, spell, force, 0, 4, success))) {
          vict = ch;
          ch = temp;
        }
        if (success <= 0) {
          act("$n easily dodges it, and the beam flickers and vanishes.", FALSE, vict, 0, 0, TO_ROOM);
          send_to_char("You easily dodge it!\r\n", vict);
        } else {
          success -= success_test(GET_BOD(vict) + GET_BODY_POOL(vict) + GET_POWER(vict, ADEPT_TEMPERATURE_TOLERANCE), force - (GET_IMPACT(vict) / 2));
          int dam = convert_damage(stage(success, basedamage));
          if (!AWAKE(vict)) {
            act("$n's body recoils in pain as the laser beam finds its mark.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel an extremely uncomfortable and painful burning sensation.\r\n", vict);
          } else if (GET_PHYSICAL(vict) - (dam * 100) <= 0) {
            act("$n is cleanly pierced by the laser beam, the hole cut in $s body smoking as they drop like a rock.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel your body cleanly pierced by the laser beam, which leaves a smoking hole in your body.\r\n", vict);
          } else if (GET_PHYSICAL(vict) - (dam * 100) <= 300) {
            act("$n is almost pierced by the laser beam, pain filling $s body as a thin wisp of smoke rises from $m.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("Your body is filled with intense pain as the laser beam strikes you, inflicting a cauterized wound.\r\n", vict);
          } else if (GET_PHYSICAL(vict) - (dam * 100) <= 700) {
            act("$n jolts back as the laser strikes $m, $s body shuddering in pain as the laser beam dissipates.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("Pain flashes through your body as the laser strikes, your body shuddering at the intense heat.\r\n", vict);
          } else if (dam > 0) {
            act("$n visibly flinches as the laser connects, but otherwise seems fine.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You flinch as the laser strikes you, feeling an intense heat for a moment.\r\n", vict);
          } else {
            act("The laser beam strikes $n, but seems to be easily absorbed.", FALSE, vict, 0, ch, TO_ROOM);
            send_to_char("Your body absorbs the laser beam without injury.\r\n", vict);
          }

          // Lasers can pierce multiple worn objects. 1/51 chance per item.
          for (int i = 0; i < NUM_WEARS; i++) {
            struct obj_data *eq = GET_EQ(vict, i);
            if (eq && !number(0, 50))
              damage_obj(vict, eq, force, DAMOBJ_PIERCE);
          }

          if (!damage(ch, vict, dam, TYPE_MANIPULATION_SPELL, PHYSICAL)) {
            if (IS_NPC(vict) && !IS_NPC(ch))
              GET_LASTHIT(vict) = GET_IDNUM(ch);
          }
          else if (reflected || cast_by_npc) {
            // Janky crash avoidance: If we killed our target and we're an NPC, bail out immediately.
            return;
          }
        }
        spell_drain(reflected ? vict : ch, spell, force, basedamage);
      }
      break;
    case SPELL_STEAM:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!AWAKE(vict))
          target_modifiers -= 2;
        else {
          // Dodge test: You must be awake.
          success -= success_test(GET_DODGE(vict) + GET_POWER(vict, ADEPT_SIDESTEP), 4 + damage_modifier(vict, buf, sizeof(buf)));
        }
        success += success_test(skill, 4 + target_modifiers);

        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with your steam cloud.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

        send_to_char("You see a cloud of steam vapours rush towards you!\r\n", vict);

        if (success <= 0) {
          act("Your steam spell harmlessly evaporates as $n dodges it.", FALSE, vict, 0, ch, TO_VICT);
          send_to_char("You easily dodge it!\r\n", vict);
          act("$n dodges out of the way of a cloud of steam.", FALSE, vict, 0, ch, TO_NOTVICT);
        } else {
          success -= success_test(GET_BOD(vict) + GET_BODY_POOL(vict) + GET_POWER(vict, ADEPT_TEMPERATURE_TOLERANCE), force - (GET_IMPACT(vict) / 2));
          int dam = convert_damage(stage(success, basedamage));
          if (!AWAKE(vict)) {
            act("$n's body reels from the blast of steam.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel lightheaded from the blast of steam.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 0) {
            act("$n chokes and collapses to the ground from the steam vapours.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("It slams into you and robs the breath from your lungs, choking you.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 300) {
            act("$n flounders backwards, almost losing $s footing, as $e is choked by the steam cloud.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You flounder backwards, feeling lightheaded as the steam threatens to choke you.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 700) {
            act("$n steps back and coughs a few times to catch their breath.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You step back as the steam hits you, feeling a little short on oxygen.\r\n", vict);
          } else if (dam > 0) {
            act("$n blanches as they're exposed briefly to the steam.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You blanch as the feeling of hot steam washes over your face.\r\n", vict);
          } else {
            send_to_char("It rushes past you, not causing any damage.\r\n", vict);
            act("$n doesn't seem hurt by your steam spell.", FALSE, vict, 0, ch, TO_VICT);
          }
          if (!damage(ch, vict, dam, TYPE_MANIPULATION_SPELL, MENTAL)) {
            if (IS_NPC(vict) && !IS_NPC(ch))
              GET_LASTHIT(vict) = GET_IDNUM(ch);
          }
          else if (reflected || cast_by_npc) {
            // Janky crash avoidance: If we killed our target and we're an NPC, bail out immediately.
            return;
          }
        }
        spell_drain(ch, spell, force, basedamage);
      }
      break;
    case SPELL_THUNDERBOLT:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!AWAKE(vict))
          target_modifiers -= 2;
        else {
          // Dodge test: You must be awake.
          success -= success_test(GET_DODGE(vict) + GET_POWER(vict, ADEPT_SIDESTEP), 4 + damage_modifier(vict, buf, sizeof(buf)));
        }
        success += success_test(skill, 4 + target_modifiers);

        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with thunderbolt.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

        act("The air around $n explodes into a deafening roar!\r\n", FALSE, ch, 0, 0, TO_ROOM);
        send_to_char("The air around you explodes into a deafening roar!\r\n", vict);

        if (success <= 0) {
          act("Your thunderbolt spell harmlessly echoes as $n dodges it.", FALSE, vict, 0, ch, TO_VICT);
          send_to_char("You easily dodge it!\r\n", vict);
          act("$n dodges out of the way of the concussive blast.", FALSE, vict, 0, ch, TO_NOTVICT);
        } else {
          success -= success_test(GET_BOD(vict) + GET_BODY_POOL(vict), force - (GET_IMPACT(vict) / 2));
          int dam = convert_damage(stage(success, basedamage));
          if (!AWAKE(vict)) {
            act("$n's shudders from the concussive blast.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel dizzy from the concussive blast.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 0) {
            act("$n is violently thrown to the ground by the blast.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("It slams into you and rattles your brain and organs.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 300) {
            act("$n is shoved backwards, almost losing $s footing as the blast washes over them.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("You're shoved backwards from the intensity of the concussive blast.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 700) {
            act("$n is shoved back and has to shake their head to get their bearings.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("You're shoved back as the concussive blast hits you, feeling a bit shaken up.\r\n", vict);
          } else if (dam > 0) {
            act("$n flinches as the blast passes by them.", TRUE, vict, 0, 0, TO_ROOM);
            send_to_char("You flinch as the blast passes by you.\r\n", vict);
          } else {
            send_to_char("It rolls past you, not causing any damage.\r\n", vict);
            act("$n doesn't seem hurt by your thunderbolt spell.", FALSE, vict, 0, ch, TO_VICT);
          }
          if (!damage(ch, vict, dam, TYPE_MANIPULATION_SPELL, MENTAL)) {
            if (IS_NPC(vict) && !IS_NPC(ch))
              GET_LASTHIT(vict) = GET_IDNUM(ch);
          }
          else if (reflected || cast_by_npc) {
            // Janky crash avoidance: If we killed our target and we're an NPC, bail out immediately.
            return;
          }
        }
        spell_drain(ch, spell, force, basedamage);
      }
      break;
    case SPELL_WATERBOLT:
      {
        if (would_become_killer(ch, vict)) {
          send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
          return;
        }

        if (!AWAKE(vict))
          target_modifiers -= 2;
        else {
          // Dodge test: You must be awake.
          success -= success_test(GET_DODGE(vict) + GET_POWER(vict, ADEPT_SIDESTEP), 4 + damage_modifier(vict, buf, sizeof(buf)));
        }
        success += success_test(skill, 4 + target_modifiers);

        if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_KILLER) && !IS_NPC(vict)) {
          act("You have the KILLER flag, so you can't affect $N with waterbolt.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }
        SET_WAIT_STATE_AND_COMBAT_STATUS_AFTER_OFFENSIVE_SPELLCAST;

        act("$n conjures up a bolt of high-velocity water!", FALSE, ch, 0, vict, TO_NOTVICT);
        send_to_char("You see a bolt of water head towards you!\r\n", vict);

        if (success <= 0) {
          act("Your waterbolt spell harmlessly evaporates as $n dodges it.", FALSE, vict, 0, ch, TO_VICT);
          send_to_char("You easily dodge it!\r\n", vict);
          act("$n dodges out of the way of the bolt of water.", FALSE, vict, 0, ch, TO_NOTVICT);
        } else {
          success -= success_test(GET_BOD(vict) + GET_BODY_POOL(vict), force - (GET_IMPACT(vict) / 2));
          int dam = convert_damage(stage(success, basedamage));
          if (!AWAKE(vict)) {
            act("$n stumbles as they're splashed with water.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You stumble back as the bolt of water connects.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 0) {
            act("$n is knocked to the ground from the force of the rushing water.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("It slams into you like a sack of bricks, knocking you to the ground.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 300) {
            act("$n stumbles backwards, almost losing $s footing, as $e is hit by the bolt of water.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You stumble backwards, absolutely drenched as the water slams into you at full force.\r\n", vict);
          } else if (GET_MENTAL(vict) - (dam * 100) <= 700) {
            act("$n steps back, and shakes $s limbs to dry off.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You step back as the water hits you, feeling like you swam a mile.\r\n", vict);
          } else if (dam > 0) {
            act("$n stumbles, knocked off balance by the water bolt.", FALSE, vict, 0, 0, TO_ROOM);
            send_to_char("You feel the water bolt strike you and splash across your face.\r\n", vict);
          } else {
            send_to_char("It rushes past you, not causing any damage.\r\n", vict);
            act("$n doesn't seem hurt by your waterbolt spell.", FALSE, vict, 0, ch, TO_VICT);
          }
          if (!damage(ch, vict, dam, TYPE_MANIPULATION_SPELL, MENTAL)) {
            if (IS_NPC(vict) && !IS_NPC(ch))
              GET_LASTHIT(vict) = GET_IDNUM(ch);
          }
          else if (reflected || cast_by_npc) {
            // Janky crash avoidance: If we killed our target and we're an NPC, bail out immediately.
            return;
          }
        }
        spell_drain(ch, spell, force, basedamage);
      }
      break;
    case SPELL_FLAME_AURA:
      {
        // No double-aura-ing.
        if (MOB_FLAGGED(vict, MOB_FLAMEAURA)) {
          send_to_char("They already have a flame aura.\r\n", ch);
          return;
        }

        // Specific message checking if they're already affected by the flag.
        for (struct sustain_data *sust = GET_SUSTAINED(vict); sust; sust = sust->next) {
          if (!sust->is_caster_record && (sust->spell == SPELL_FLAME_AURA)) {
            send_to_char("They already have a flame aura.\r\n", ch);
            return;
          }
        }

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));

        if (ritual_successes >= 0) {
          success = ritual_successes;
        } else {
          success = success_test(skill, 4 + target_modifiers);
        }

        if (success > 0 && !AFF_FLAGGED(ch, AFF_FLAME_AURA)) {
          act("$n's body is enveloped in an aura of fierce flames.", TRUE, vict, 0, 0, TO_ROOM);
          send_to_char("Your body is enveloped in an aura of fierce flames.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, direct_sustain);
      }
      break;
    case SPELL_LEVITATE:
      {
        if (AFF_FLAGGED(vict, AFF_LEVITATE)) {
          act("$N is already affected by the levitate spell.", FALSE, ch, 0, vict, TO_CHAR);
          return;
        }

        WAIT_STATE(ch, (int) (SPELL_WAIT_STATE_TIME));
        
        if (ritual_successes >= 0) {
          success = ritual_successes;
        } else {
          success = success_test(skill, 4 + target_modifiers);
        }

        if (success > 0) {
          char msg_buf[500];
          snprintf(msg_buf, sizeof(msg_buf), "$n's feet gently lift off from the ground as $e begin%s to levitate.", HSSH_SHOULD_PLURAL(ch) ? "s" : "");
          act(msg_buf, TRUE, vict, 0, 0, TO_ROOM);
          send_to_char("Your feet gently lift off from the ground as you begin to levitate.\r\n", vict);
          act("You successfully sustain that spell on $N.", FALSE, ch, 0, vict, TO_CHAR);
          direct_sustain = create_sustained(ch, vict, spell, force, 0, success, spells[spell].draindamage);
        } else
          send_to_char(FAILED_CAST, ch);
        spell_drain(ch, spell, force, direct_sustain);
      }
      break;
  }
}

void cast_manipulation_spell(struct char_data *ch, int spell, int force, char *arg, struct char_data *mob) {
  struct char_data *vict = NULL;
  int basedamage = 0;

  switch (spell)
  {
    case SPELL_LASER:
    case SPELL_NOVA:
    case SPELL_STEAM:
    case SPELL_SMOKECLOUD:
    case SPELL_THUNDERBOLT:
    case SPELL_THUNDERCLAP:
    case SPELL_WATERBOLT:
    case SPELL_SPLASH:
    case SPELL_ACIDSTREAM:
    case SPELL_TOXICWAVE:
    case SPELL_FLAMETHROWER:
    case SPELL_FIREBALL:
    case SPELL_LIGHTNINGBOLT:
    case SPELL_BALLLIGHTNING:
    case SPELL_CLOUT:
      two_arguments(arg, buf, buf1);
      if (get_ch_in_room(ch)->peaceful) {
        send_to_char("This room just has a peaceful, easy feeling...\r\n", ch);
        return;
      }
      if (!*buf) {
        send_to_char("What damage level do you wish to cast that spell at?\r\n", ch);
        return;
      } else {
        for (basedamage = 0; *wound_name[basedamage] != '\n'; basedamage++)
          if (is_abbrev(buf, wound_name[basedamage]))
            break;
        if (basedamage > DEADLY || basedamage == 0) {
          send_to_char(ch, "'%s' is not a valid damage level, please choose between Light, Moderate, Serious and Deadly.\r\n", capitalize(buf));
          return;
        }
      }
      if (*buf1)
        vict = get_char_room_vis(ch, buf1);
      if (ch == vict) {
        send_to_char("You can't target yourself with a damaging manipulation spell!\r\n", ch);
        return;
      }
      break;
    default:
      if (mob)
        vict = mob;
      else if (*arg)
        vict = get_char_room_vis(ch, arg);
  }

  if (spell != SPELL_LIGHT && spell != SPELL_SHADOW && spell != SPELL_POLTERGEIST && spell != SPELL_ICESHEET) {
    if (!check_spell_victim(ch, vict, spell, arg))
      return;
  }

  raw_cast_manipulation_spell(ch, vict, spell, force, mob, -1, basedamage);
}

void cast_spell(struct char_data *ch, int spell, int sub, int force, char *arg)
{
  /* Cast triggers get a look before the spell goes off. The room sees
   * every cast; a named target sees the ones aimed at it. Any of them may
   * stop the cast. */
  {
    struct char_data *targ_ch = NULL;
    struct obj_data *targ_obj = NULL;

    if (arg && *arg) {
      char targ_name[MAX_INPUT_LENGTH];
      one_argument(arg, targ_name);
      if (*targ_name) {
        if (!(targ_ch = get_char_room_vis(ch, targ_name)))
          targ_obj = get_obj_in_list_vis(ch, targ_name, ch->in_room ? ch->in_room->contents : NULL);
      }
    }

    if (!cast_wtrigger(ch, targ_ch, targ_obj, spell))
      return;
    if (targ_ch && !cast_mtrigger(ch, targ_ch, spell))
      return;
    if (targ_obj && !cast_otrigger(ch, targ_obj, spell))
      return;
  }

  if (spells[spell].duration == SUSTAINED)
  {
    if (GET_SUSTAINED_NUM(ch) >= GET_SKILL(ch, SKILL_SORCERY)) {
      send_to_char("You cannot sustain any more spells: You're limited by your Sorcery skill.\r\n", ch);
      return;
    }
  }
  switch (spells[spell].category)
  {
  case COMBAT:
    cast_combat_spell(ch, spell, force, arg);
    break;
  case DETECTION:
    cast_detection_spell(ch, spell, force, arg, NULL);
    break;
  case HEALTH:
    cast_health_spell(ch, spell, sub, force, arg, NULL);
    break;
  case ILLUSION:
    cast_illusion_spell(ch, spell, force, arg, NULL);
    break;
  case MANIPULATION:
    cast_manipulation_spell(ch, spell, force, arg, NULL);
    break;
  }
}

bool mob_magic(struct char_data *ch)
{
  // Elementals don't get to cast: it breaks the game.
  if (!FIGHTING(ch) || IS_PC_CONJURED_ELEMENTAL(ch))
    return FALSE;

  // If you're an NPC and your target is already down, chill out.
  if (IS_NPC(ch) && GET_POS(FIGHTING(ch)) <= POS_MORTALLYW) {
    return FALSE;
  }

  // Prevent casting in heavily polluted rooms.
  if (ch->in_room && GET_BACKGROUND_COUNT(ch->in_room) >= 4) {
    return FALSE;
  }

  char buf[MAX_STRING_LENGTH], rbuf[5000];
  int spell = 0, sub = 0, force, magic = GET_MAG(ch) / 100;
  int wound_level = number(MIN_MOB_COMBAT_MAGIC_WOUND, MAX_MOB_COMBAT_MAGIC_WOUND);

  // Low willpower causes them to always throw the strongest spell they can. Caps at 12, even if their magic is higher.
  if (GET_WIL(ch) <= 2)
    force = MIN(magic, 12);

  // Higher willpower means they're more moderate about it and risk less mental damage as a result.
  else force = MIN(magic, number(MIN_MOB_COMBAT_MAGIC_FORCE, MAX_MOB_COMBAT_MAGIC_FORCE));

  // Use different tactics on astral projections: We can't hurt them with physical spells.
  if (IS_ASTRAL(FIGHTING(ch))) {
    switch (number(0, 1)) {
      case 0:
        spell = SPELL_MANABOLT;
        break;
      case 1:
        spell = SPELL_STUNBOLT;
        break;
      default:
        spell = SPELL_STUNBOLT;
        break;
    }
  }
  // For stunned / morted folks, we don't want to unnecessarily wreck their gear, so we just hit them with pure damage.
  else if (GET_POS(FIGHTING(ch)) <= POS_STUNNED) {
    if (GET_BOD(FIGHTING(ch)) <= 6) {
      spell = SPELL_POWERBOLT;
    } else if (GET_WIL(FIGHTING(ch)) < 6) {
      spell = SPELL_MANABOLT;
    } else {
      spell = SPELL_STUNBOLT;
    }
  }
  // Normal combat.
  else {
    if (magic >= 12) {
      // High-tier mage NPCs cast "intelligently" by prioritizing getting TN penalties on the enemy.

      // We only want to cast these NBC-blocked things against chars without NBC protections. There's a chance for them to fire
      // below anyways, so there's no need to have any random chance of casting them here.
      bool nbc_immunity_ok = !is_ch_immune_to_nbc(FIGHTING(ch));

      if (nbc_immunity_ok) {
        // We want the +4 enemy TN from acid.
        if (!AFF_FLAGGED(FIGHTING(ch), AFF_ACID) && !number(0, 2)) {
          spell = SPELL_ACIDSTREAM;

          // No need to overcast this one.
          force = MIN(force, 3);

          // Light works just fine. We care most about the acid cloud.
          wound_level = LIGHT;
        }
        // And from being on fire.
        else if (GET_CHAR_FIRE_DURATION(FIGHTING(ch)) <= 0 && !number(0, 2)) {
          spell = SPELL_FLAMETHROWER;

          // Force doesn't matter for hitting.
          force = MIN(force, 3);
          
          // We want the highest chance of igniting them.
          wound_level = DEADLY;
        }
      }

      // If we didn't select a spell above:
      if (!spell) {
        // Make sure they've got a +TN from confusion.
        if (!affected_by_spell(FIGHTING(ch), SPELL_CONFUSION) && !number(0, 3)) {
          spell = SPELL_CONFUSION;

          // Force matters for Confusion. We want the highest possible TNs.
          force = MAX(magic, force);
        }

        // We're satisfied with our debuffs. Move on to the standard combat casting logic.
        else {
          wound_level = MAX(wound_level, SERIOUS);
        }
      }
    }

    while (!spell) {
      switch (number (0, 27)) { // If you're adding more cases to this switch, increase this number to match!
        case 0:
        case 1:
        case 2:
        case 3:
        case 4:
        case 5:
        case 6:
        case 7:
          if (GET_BOD(FIGHTING(ch)) <= 6) {
            spell = SPELL_POWERBOLT;
          } else if (GET_WIL(FIGHTING(ch)) < 6) {
            spell = SPELL_MANABOLT;
          } else {
            spell = SPELL_STUNBOLT;
          }
          break;
        case 10:
        case 11:
        case 12:
          if (!affected_by_spell(FIGHTING(ch), SPELL_CONFUSION))
            spell = SPELL_CONFUSION;
          break;
        case 13:
        case 14:
          if (GET_CHAR_FIRE_DURATION(FIGHTING(ch)) <= 0)
            spell = SPELL_FLAMETHROWER;
          break;
        case 8:
        case 9:
        case 15:
        case 19:
        case 27:
          if (!AFF_FLAGGED(FIGHTING(ch), AFF_ACID))
            spell = SPELL_ACIDSTREAM;
          break;
        case 16:
        case 17:
          spell = SPELL_LIGHTNINGBOLT;
          break;
        case 18:
          spell = SPELL_CLOUT;
          break;
        case 20:
        case 21:
        case 22:
          if (!affected_by_spell(FIGHTING(ch), SPELL_IGNITE) && GET_CHAR_FIRE_DURATION(FIGHTING(ch)) <= 0)
            spell = SPELL_IGNITE;
          break;
        case 23:
          spell = SPELL_LASER;
          break;
        case 24:
          spell = SPELL_STEAM;
          break;
        case 25:
          spell = SPELL_THUNDERBOLT;
          break;
        case 26:
          spell = SPELL_WATERBOLT;
          break;
      }
    }
  }

  switch (spell) {
    case SPELL_FLAMETHROWER:
    case SPELL_MANABOLT:
    case SPELL_STUNBOLT:
    case SPELL_POWERBOLT:
    case SPELL_ACIDSTREAM:
    case SPELL_LIGHTNINGBOLT:
    case SPELL_CLOUT:
    case SPELL_LASER:
    case SPELL_STEAM:
    case SPELL_THUNDERBOLT:
    case SPELL_WATERBOLT:
      snprintf(buf, sizeof(buf), "%s %s", wound_name[wound_level], GET_CHAR_NAME(FIGHTING(ch)));
      break;
    default:
      strlcpy(buf, GET_CHAR_NAME(FIGHTING(ch)), sizeof(buf));
  }
  snprintf(rbuf, sizeof(rbuf), "mob_magic: force is %d, spell is %d (%s), invocation is '%s'", force, spell, spells[spell].name, buf);
  act(rbuf, FALSE, ch, 0, 0, TO_ROLLS);
  cast_spell(ch, spell, sub, force, buf);
  return TRUE;
}


bool check_spirit_sector(struct room_data *room, int spirit)
{
  if ((spirit == SPIRIT_WIND || spirit == SPIRIT_MIST || spirit == SPIRIT_STORM)) {
    if (SECT(room) == SPIRIT_HEARTH || SECT(room) == SPIRIT_FOREST || ROOM_FLAGGED(room, ROOM_INDOORS))
      return FALSE;
  } else if (SECT(room) != spirit)
    return FALSE;
  return TRUE;
}

void circle_build(struct char_data *ch, char *type, int force)
{
  long cost = ((long) force) * force;
  
  FAILURE_CASE(IS_WORKING(ch), "You're too busy.");
  FAILURE_CASE(GET_TRADITION(ch) != TRAD_HERMETIC, "Only hermetic mages can construct hermetic circles.");
  FAILURE_CASE(ch->in_veh, "You can't build circles inside vehicles.");
  FAILURE_CASE_PRINTF(GET_NUYEN(ch) < cost, "You need %d nuyen for the materials needed to construct that circle.", cost);
  FAILURE_CASE(force > (int) (GET_REAL_MAG(ch) / 100), "You can't build a circle with a force higher than your unmodified magic rating.");
  
  int element = 0;
  for (;element < NUM_ELEMENTS; element++)
    if (is_abbrev(type, elements[element].name))
      break;

  FAILURE_CASE(element == NUM_ELEMENTS, "What element do you wish to dedicate this circle to?");
  
  lose_nuyen(ch, cost, NUYEN_OUTFLOW_LODGE_AND_CIRCLE);
  struct obj_data *obj = read_object(OBJ_HERMETIC_CIRCLE, VIRTUAL, OBJ_LOAD_REASON_MAGIC_BUILD);
  GET_MAGIC_TOOL_RATING(obj) = force;
  GET_MAGIC_TOOL_TOTEM_OR_ELEMENT(obj) = element;
  GET_MAGIC_TOOL_OWNER(obj) = GET_IDNUM(ch);

  if (GET_LEVEL(ch) > 1) {
    send_to_char("You use your staff powers to greatly accelerate the artistic process.\r\n", ch);
    GET_MAGIC_TOOL_BUILD_TIME_LEFT(obj) = 1;
  } else
    GET_MAGIC_TOOL_BUILD_TIME_LEFT(obj) = force * 60;

  AFF_FLAGS(ch).SetBit(AFF_CIRCLE);
  GET_BUILDING(ch) = obj;
  obj_to_room(obj, ch->in_room);
  send_to_char("You begin to draw a hermetic circle.\r\n", ch);
  act("$n begins to draw a hermetic circle.\r\n", FALSE, ch, 0, 0, TO_ROOM);
}

void lodge_build(struct char_data *ch, int force)
{
  int cost = force * 500;

  FAILURE_CASE(IS_WORKING(ch), "You're too busy.");
  FAILURE_CASE(GET_TRADITION(ch) != TRAD_SHAMANIC, "Only shamans can build lodges.");
  FAILURE_CASE(ch->in_veh, "You can't build lodges inside vehicles.");
  FAILURE_CASE_PRINTF(GET_NUYEN(ch) < cost, "You need %d nuyen for the materials needed to construct that lodge.", cost);
  FAILURE_CASE(force > (int) (GET_REAL_MAG(ch) / 100), "You can't build a lodge with a force higher than your unmodified magic rating.");
  
  lose_nuyen(ch, cost, NUYEN_OUTFLOW_LODGE_AND_CIRCLE);
  struct obj_data *obj = read_object(OBJ_SHAMANIC_LODGE, VIRTUAL, OBJ_LOAD_REASON_MAGIC_BUILD);
  GET_MAGIC_TOOL_RATING(obj) = force;
  GET_MAGIC_TOOL_TOTEM_OR_ELEMENT(obj) = GET_TOTEM(ch);
  GET_MAGIC_TOOL_OWNER(obj) = GET_IDNUM(ch);
  if (GET_LEVEL(ch) > 1) {
    send_to_char("You use your staff powers to greatly accelerate the construction process.\r\n", ch);
    GET_MAGIC_TOOL_BUILD_TIME_LEFT(obj) = 1;
  } else
    GET_MAGIC_TOOL_BUILD_TIME_LEFT(obj) = force * 60 * 5;
  AFF_FLAGS(ch).SetBit(AFF_LODGE);
  GET_BUILDING(ch) = obj;
  obj_to_room(obj, ch->in_room);
  send_to_char(ch, "You begin to build a lodge to %s.\r\n", totem_types[GET_TOTEM(ch)]);
  act("$n begins to build a lodge.\r\n", FALSE, ch, 0, 0, TO_ROOM);
}

struct char_data *create_elemental(struct char_data *ch, int type, int force, int idnum, int trad)
{
  struct char_data *mob;
  if (trad == TRAD_HERMETIC)
    mob = read_mobile(elements[type].vnum, VIRTUAL);
  else
    mob = read_mobile(spirits[type].vnum, VIRTUAL);
  mob->mob_loaded_in_room = 0;
  GET_REAL_BOD(mob) = force;
  GET_REAL_QUI(mob) = force;
  GET_REAL_STR(mob) = force;
  GET_REAL_CHA(mob) = force;
  GET_REAL_INT(mob) = force;
  GET_REAL_WIL(mob) = force;
  GET_ESS(mob) = force * 100;
  GET_LEVEL(mob) = force;
  GET_ASTRAL(mob) = (sh_int) force * 1.5;
  GET_SPIRIT_OR_ELEMENTAL_SUMMONER(mob) = GET_IDNUM(ch);
  GET_SPIRIT_OR_ELEMENTAL_TYPE(mob) = type;
  GET_SPIRIT_OR_ELEMENTAL_FORCE(mob) = force;
  GET_GRADE(mob) = idnum;
  if (trad == TRAD_HERMETIC)
    switch (type)
    {
    case ELEM_EARTH:
      GET_REAL_BOD(mob) += 4;
      GET_REAL_QUI(mob) -= 2;
      GET_REAL_STR(mob) += 4;
      break;
    case ELEM_FIRE:
      GET_REAL_BOD(mob)++;
      GET_REAL_QUI(mob) += 2;
      GET_REAL_STR(mob) -= 2;
      break;
    case ELEM_AIR:
      GET_REAL_BOD(mob) -= 2;
      GET_REAL_QUI(mob) += 3;
      GET_REAL_STR(mob) -= 3;
      break;
    case ELEM_WATER:
      GET_REAL_BOD(mob) += 2;
      break;
    }
  else
    switch (type)
    {
    case SPIRIT_CITY:
    case SPIRIT_FIELD:
    case SPIRIT_HEARTH:
      GET_REAL_BOD(mob)++;
      GET_REAL_QUI(mob) += 2;
      GET_REAL_STR(mob) -= 2;
      break;
    case SPIRIT_DESERT:
    case SPIRIT_FOREST:
    case SPIRIT_MOUNTAIN:
    case SPIRIT_PRAIRIE:
      GET_REAL_BOD(mob) += 4;
      GET_REAL_QUI(mob) -= 2;
      GET_REAL_STR(mob) += 4;
      break;
    case SPIRIT_MIST:
    case SPIRIT_STORM:
    case SPIRIT_WIND:
      GET_REAL_BOD(mob) -= 2;
      GET_REAL_QUI(mob) += 3;
      GET_REAL_STR(mob) -= 3;
      break;
    case SPIRIT_LAKE:
    case SPIRIT_RIVER:
    case SPIRIT_SEA:
    case SPIRIT_SWAMP:
      GET_REAL_BOD(mob) += 2;
      break;
    }
  char_to_room(mob, get_ch_in_room(ch));
  add_follower(mob, ch);
  AFF_FLAGS(ch).SetBit(AFF_GROUP);
  AFF_FLAGS(mob).SetBit(AFF_GROUP);
  affect_total(mob);
  return mob;
}

ACMD(do_contest)
{
  if (GET_ASPECT(ch) == ASPECT_SORCERER || GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE || !GET_SKILL(ch, SKILL_CONJURING)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  if (!can_take_exclusive_magical_action(ch, "contesting")) {
    // message was sent in function
    return;
  }
  struct char_data *mob, *caster = NULL;
  skip_spaces(&argument);
  if (!(mob = get_char_room_vis(ch, argument))) {
    send_to_char(ch, "Contest the binding of which %s?\r\n", GET_TRADITION(ch) ? "nature spirit" : "elemental");
    return;
  }
  if (GET_CHA(ch) <= GET_NUM_SPIRITS(ch)) {
    send_to_char(ch, "You cannot have any more %ss bound to you.\r\n", GET_TRADITION(ch) ? "nature spirit" : "elemental");
    return;
  }
  if (GET_TRADITION(ch) == TRAD_SHAMANIC && (GET_MOB_VNUM(mob) < 29 || GET_MOB_VNUM(mob) > 42)) {
    send_to_char("You can only contest the binding of a nature spirit.\r\n", ch);
    return;
  } else if (GET_TRADITION(ch) == TRAD_HERMETIC && (GET_MOB_VNUM(mob) < 25 || GET_MOB_VNUM(mob) > 28)) {
    send_to_char("You can only contest the binding of an elemental.\r\n", ch);
    return;
  }
  if (GET_ACTIVE(mob) == GET_IDNUM(ch)) {
    send_to_char(ch, "You already have that %s bound to you!\r\n", GET_TRADITION(ch) ? "nature spirit" : "elemental");
    return;
  }
  if (!GET_ACTIVE(mob)) {
    send_to_char("You can't bind a free spirit!\r\n", ch);
    return;
  }
  for (struct descriptor_data *d = descriptor_list; d; d = d->next)
    if (d->character && GET_IDNUM(d->character) == GET_ACTIVE(mob)) {
      caster = d->character;
      break;
    }
  if (!caster) {
    send_to_char("You fain to gain control!\r\n", ch);
    return;
  }
  int chskill = GET_SKILL(ch, SKILL_CONJURING), caskill = GET_SKILL(ch, SKILL_CONJURING) + GET_CHA(ch);

  for (int i = 0; i < NUM_WEARS; i++) {
    if (GET_EQ(caster, i)
        && GET_OBJ_TYPE(GET_EQ(caster, i)) == ITEM_FOCUS
        && GET_FOCUS_TYPE(GET_EQ(caster, i)) == FOCI_SPIRIT
        && focus_is_usable_by_ch(GET_EQ(caster, i), caster)
        && GET_FOCUS_BONDED_SPIRIT_OR_SPELL(GET_EQ(caster, i)) == GET_SPARE1(mob)
        && GET_FOCUS_ACTIVATED(GET_EQ(caster, i))) {
      caskill += GET_OBJ_VAL(GET_EQ(caster, i), 1);
      break;
    }
  }

  int tn = GET_LEVEL(mob) + modify_target(ch);
  int chsuc = success_test(chskill, tn);
  int casuc = success_test(caskill, tn);
  struct spirit_data *temp;
  if (chsuc < 1 && casuc < 1) {
    for (struct spirit_data *sdata = GET_SPIRIT(caster); sdata; sdata = sdata->next) {
      if (sdata->id == GET_GRADE(mob)) {
        REMOVE_FROM_LIST(sdata, GET_SPIRIT(caster), next);
        delete sdata;
        break;
      }
    }
    
    // Cleanup
    GET_ELEMENTALS_DIRTY_BIT(caster) = TRUE;
    GET_NUM_SPIRITS(caster)--;

    if (GET_MOB_VNUM(mob) < 25 || GET_MOB_VNUM(mob) > 28) {
      act("$n senses an opportunity and vanishes!", TRUE, mob, 0, 0, TO_ROOM);
      extract_char(mob);
    } else {
      MOB_FLAGS(mob).SetBit(MOB_AGGRESSIVE);
      act("$n becomes uncontrolled!", TRUE, mob, 0, 0, TO_ROOM);
      GET_ACTIVE(mob) = 0;
    }
  } else if (chsuc > casuc) {
    send_to_char(ch, "You steal control of %s!\r\n", GET_NAME(mob));
    snprintf(buf, sizeof(buf), "$n steals control of %s!", GET_NAME(mob));
    act(buf, FALSE, ch, 0, caster, TO_VICT);
    for (struct spirit_data *sdata = GET_SPIRIT(caster); sdata; sdata = sdata->next)
      if (sdata->id == GET_GRADE(mob)) {
        REMOVE_FROM_LIST(sdata, GET_SPIRIT(caster), next);
        sdata->services = chsuc - casuc;
        sdata->next = GET_SPIRIT(ch);
        GET_SPIRIT(ch) = sdata->next;
        GET_NUM_SPIRITS(ch)++;
        GET_NUM_SPIRITS(caster)--;
        GET_ELEMENTALS_DIRTY_BIT(ch) = TRUE;
        GET_ELEMENTALS_DIRTY_BIT(caster) = TRUE;
        break;
      }
    GET_ACTIVE(mob) = GET_IDNUM(ch);
  } else {
    send_to_char("You fail to gain control!\r\n", ch);
    snprintf(buf, sizeof(buf), "$n tries to steal control of %s!", GET_NAME(mob));
    act(buf, FALSE, ch, 0, caster, TO_VICT);
  }

  // We want to apply drain damage to both the caster and the ch even if one or both dies, so we do this janky method of damaging and returning.
  if (conjuring_drain(caster, GET_LEVEL(mob)))
    caster = nullptr;
  if (conjuring_drain(ch, GET_LEVEL(mob)))
    ch = nullptr;
  if (!ch || !caster)
    return;
}
ACMD(do_unbond)
{
  FAILURE_CASE(IS_NPC(ch), "NPCs can't unbond.");

  if (GET_TRADITION(ch) == TRAD_MUNDANE) {
    send_to_char("You can't unbond something with no sense of the astral plane.\r\n", ch);
    return;
  }
  struct obj_data *obj = NULL;
  struct char_data *vict;
  if (!argument || !*argument) {
    send_to_char("You need to specify something to unbond.\r\n", ch);
    return;
  }
  if (!generic_find(argument,  FIND_OBJ_INV | FIND_OBJ_EQUIP, ch, &vict, &obj)) {
    send_to_char(ch, "You don't have a '%s'.\r\n", argument);
    return;
  }

  // Newbies get to refund their force points.
  if (PLR_FLAGGED(ch, PLR_NOT_YET_AUTHED)) {
    switch (GET_OBJ_TYPE(obj)) {
      case ITEM_FOCUS:
        if (GET_FOCUS_BONDED_TO(obj) != GET_IDNUM(ch)) {
          send_to_char(ch, "%s is not bonded to you.\r\n", GET_OBJ_NAME(obj));
          return;
        }

        GET_FOCUS_BONDED_TO(obj) = GET_FOCUS_BONDED_SPIRIT_OR_SPELL(obj) = GET_FOCUS_TRADITION(obj) = 0;
        GET_FORCE_POINTS(ch) += get_focus_bond_cost(obj);
        break;
      case ITEM_WEAPON:
        if (!WEAPON_IS_FOCUS(obj) || !is_weapon_focus_usable_by(obj, ch)) {
          send_to_char(ch, "%s is not bonded to you.\r\n", GET_OBJ_NAME(obj));
          return;
        }

        GET_WEAPON_FOCUS_BONDED_BY(obj) = GET_WEAPON_FOCUS_BOND_STATUS(obj) = 0;
        GET_FORCE_POINTS(ch) += get_focus_bond_cost(obj);
        break;
      default:
        send_to_char(ch, "You can't unbond %s.\r\n", GET_OBJ_NAME(obj));
        break;
    }
    return;
  }

  if (GET_OBJ_TYPE(obj) == ITEM_FOCUS && GET_FOCUS_BONDED_TO(obj)) {
    send_to_char("You sever the focus's bond with the astral plane.\r\n", ch);
    GET_FOCUS_BONDED_TO(obj) = GET_FOCUS_BONDED_SPIRIT_OR_SPELL(obj) = GET_FOCUS_TRADITION(obj) = 0;
  } else if (GET_OBJ_TYPE(obj) == ITEM_WEAPON && WEAPON_IS_FOCUS(obj) && GET_WEAPON_FOCUS_BONDED_BY(obj) == GET_IDNUM(ch)) {
    send_to_char("You sever the weapon focus's bond with the astral plane.\r\n", ch);
    GET_WEAPON_FOCUS_BONDED_BY(obj) = GET_WEAPON_FOCUS_BOND_STATUS(obj) = 0;
  } else
    send_to_char(ch, "You can't unbond %s.\r\n", GET_OBJ_NAME(obj));
}

ACMD(do_bond)
{
  if (!*argument) {
    send_to_char("What do you want to bond?\r\n", ch);
    return;
  }
  half_chop(argument, buf1, buf2, sizeof(buf2));
  struct obj_data *obj;
  int karma = 0, spirit = 0;

  if (!argument || !*argument) {
    send_to_char("You need to specify something to bond.\r\n", ch);
    return;
  }

  // Find the object in their inventory or equipment.
  struct char_data *found_char = NULL;
  generic_find(buf1, FIND_OBJ_INV | FIND_OBJ_EQUIP, ch, &found_char, &obj);

  // No object-- failure case.
  if (!obj) {
    send_to_char(ch, "You don't have a '%s'.\r\n", buf1);
    return;
  }

  if (GET_OBJ_TYPE(obj) == ITEM_DOCWAGON) {
    FAILURE_CASE_PRINTF(GET_DOCWAGON_BONDED_IDNUM(obj) && GET_DOCWAGON_BONDED_IDNUM(obj) == GET_IDNUM(ch), 
                        "You have already activated %s.", decapitalize_a_an(GET_OBJ_NAME(obj)));

    FAILURE_CASE_PRINTF(GET_DOCWAGON_BONDED_IDNUM(obj) && GET_DOCWAGON_BONDED_IDNUM(obj) == GET_IDNUM(ch), 
                        "%s has already been activated by someone else.", CAP(GET_OBJ_NAME(obj)));

    // Message is sent in function.
    if (blocked_by_soulbinding(ch, obj))
      return;
    
    GET_DOCWAGON_BONDED_IDNUM(obj) = GET_IDNUM(ch);
    act("$p's lights begin to subtly flash in a rhythmic sequence.", FALSE,
        ch, obj, 0, TO_CHAR);
    return;
  }

  else if (GET_OBJ_TYPE(obj) == ITEM_WEAPON
           && !WEAPON_IS_GUN(obj)
           && GET_WEAPON_FOCUS_RATING(obj) > 0)
  {
    if (GET_TRADITION(ch) == TRAD_MUNDANE) {
      send_to_char("Mundanes can't bond weapon foci.\r\n", ch);
      return;
    }
    if (GET_WEAPON_FOCUS_BONDED_BY(obj) > 0 && !GET_WEAPON_FOCUS_BOND_STATUS(obj)) {
      send_to_char(ch, "%s is already bonded to %s.",
                   capitalize(GET_OBJ_NAME(obj)),
                   GET_WEAPON_FOCUS_BONDED_BY(obj) == GET_IDNUM(ch) ? "you" : "someone else");
      return;
    }
    if (((GET_MAG(ch) * 2) / 100) < GET_WEAPON_FOCUS_RATING(obj)) {
      send_to_char(ch, "%s is too powerful for you to bond! You need at least %d magic to bond it, and you have %d.\r\n", capitalize(GET_OBJ_NAME(obj)), (int) ((GET_WEAPON_FOCUS_RATING(obj) + 1) / 2), (int) (GET_MAG(ch) / 100));
      return;
    }

    if (IS_WORKING(ch)) {
      send_to_char(TOOBUSY, ch);
      return;
    }
    if (GET_POS(ch) > POS_SITTING) {
      GET_POS(ch) = POS_SITTING;
      send_to_char(ch, "You find a place to sit and work on bonding.\r\n");
    }

    if (GET_WEAPON_FOCUS_BOND_STATUS(obj) > 0) {
#ifdef ACCELERATE_FOR_TESTING
      GET_WEAPON_FOCUS_BOND_STATUS(obj) = GET_WEAPON_FOCUS_RATING(obj);
#else
      GET_WEAPON_FOCUS_BOND_STATUS(obj) = GET_WEAPON_FOCUS_RATING(obj) * 60;
#endif

      if (access_level(ch, LVL_ADMIN)) {
        send_to_char(ch, "You use your staff powers to greatly accelerate the bonding process.\r\n");
        GET_WEAPON_FOCUS_BOND_STATUS(obj) = 1;
      }

      send_to_char(ch, "You restart the ritual to bond %s.\r\n", GET_OBJ_NAME(obj));
      act("$n begins a ritual to bond $p.", TRUE, ch, obj, 0, TO_ROOM);
      AFF_FLAGS(ch).SetBit(AFF_BONDING);
      ch->char_specials.programming = obj;
      return;
    }

    karma = get_focus_bond_cost(obj);

    if (GET_KARMA(ch) < karma * 100) {
      send_to_char(ch, "You don't have enough karma to bond that (Need %d).\r\n", karma);
      return;
    }
    GET_KARMA(ch) -= karma * 100;
#ifdef ACCELERATE_FOR_TESTING
    GET_WEAPON_FOCUS_BOND_STATUS(obj) = GET_WEAPON_FOCUS_RATING(obj);
#else
    GET_WEAPON_FOCUS_BOND_STATUS(obj) = GET_WEAPON_FOCUS_RATING(obj) * 60;
#endif
    GET_WEAPON_FOCUS_BONDED_BY(obj) = GET_IDNUM(ch);

    if (access_level(ch, LVL_BUILDER)) {
      send_to_char(ch, "You use your staff powers to greatly accelerate the bonding ritual.\r\n");
      GET_WEAPON_FOCUS_BOND_STATUS(obj) = 1;
    }

    send_to_char(ch, "You begin the ritual to bond %s.\r\n", GET_OBJ_NAME(obj));
    act("$n begins a ritual to bond $p.", TRUE, ch, obj, 0, TO_ROOM);
    AFF_FLAGS(ch).SetBit(AFF_BONDING);
    ch->char_specials.programming = obj;
    return;
  }

  else if (GET_OBJ_TYPE(obj) == ITEM_FOCUS) {
    FAILURE_CASE(IS_WORKING(ch), "You're too busy.");
    FAILURE_CASE(GET_TRADITION(ch) == TRAD_MUNDANE, "As a mundane, you can't bond foci.");
    FAILURE_CASE(GET_TRADITION(ch) == TRAD_ADEPT, "Adepts can only bond weapon foci.");
    FAILURE_CASE_PRINTF(GET_FOCUS_BONDED_TO(obj) && GET_FOCUS_BONDED_TO(obj) != GET_IDNUM(ch),
                        "%s is already bonded to someone else.\r\n", capitalize(GET_OBJ_NAME(obj)));
    
    // Message is sent in function.
    if (blocked_by_soulbinding(ch, obj))
      return;

    if (GET_POS(ch) > POS_SITTING) {
      GET_POS(ch) = POS_SITTING;
      send_to_char(ch, "You find a place to sit and work.\r\n");
    }

    if (GET_FOCUS_BONDED_TO(obj) == GET_IDNUM(ch)) {
      if (GET_FOCUS_BOND_TIME_REMAINING(obj)) {

#ifdef ACCELERATE_FOR_TESTING
        GET_FOCUS_BOND_TIME_REMAINING(obj) = GET_FOCUS_FORCE(obj);
#else
        GET_FOCUS_BOND_TIME_REMAINING(obj) = GET_FOCUS_FORCE(obj) * 60;
#endif

        if (access_level(ch, LVL_BUILDER)) {
          send_to_char(ch, "You use your staff powers to greatly accelerate the bonding ritual.\r\n");
          GET_FOCUS_BOND_TIME_REMAINING(obj) = 1;
        }

        send_to_char(ch, "You restart the ritual to bond %s.\r\n", GET_OBJ_NAME(obj));
        act("$n begins a ritual to bond $p.", TRUE, ch, obj, 0, TO_ROOM);
        AFF_FLAGS(ch).SetBit(AFF_BONDING);
        ch->char_specials.programming = obj;
      } else
        send_to_char(ch, "You have already bonded %s.\r\n", GET_OBJ_NAME(obj));
    } else {
      karma = get_focus_bond_cost(obj);
      switch (GET_FOCUS_TYPE(obj)) {
        case FOCI_SPEC_SPELL:
          karma = GET_FOCUS_FORCE(obj);
          break;
        case FOCI_EXPENDABLE:
        case FOCI_SPELL_CAT:
          if (!*buf2) {
            send_to_char("Bond which spell category?\r\n", ch);
            return;
          }
          for (; spirit <= MANIPULATION; spirit++) {
            if (is_abbrev(buf2, spell_category[spirit]))
              break;
          }
          if (spirit > MANIPULATION) {
            send_to_char("That is not a valid category.\r\n", ch);
            return;
          }
          break;
        case FOCI_SPIRIT:
          if (!*buf2) {
            send_to_char(ch, "Bond which %s type?\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
            return;
          }
          if (GET_TRADITION(ch) == TRAD_HERMETIC) {
            for (; spirit < NUM_ELEMENTS; spirit++)
              if (is_abbrev(buf2, elements[spirit].name))
                break;
          } else {
            for (; spirit < NUM_SPIRITS; spirit++)
              if (is_abbrev(buf2, spirits[spirit].name))
                break;
          }
          if (GET_TRADITION(ch) == TRAD_HERMETIC ? spirit == NUM_ELEMENTS : spirit == NUM_SPIRITS) {
            send_to_char(ch, "That is not a valid %s.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
            return;
          }
          break;
        case FOCI_POWER:
        case FOCI_SUSTAINED:
        case FOCI_SPELL_DEFENSE:
          break;
        default:
          snprintf(buf, sizeof(buf), "SYSERR: Unknown focus type %d in bonding switch.", GET_FOCUS_TYPE(obj));
          mudlog(buf, ch, LOG_SYSLOG, TRUE);
          karma = 10000000;
          break;
      }
      if (GET_OBJ_VAL(obj, 0) == FOCI_SUSTAINED || GET_OBJ_VAL(obj, 0) == FOCI_SPEC_SPELL) {
        struct spell_data *spell;

        for (spell = GET_SPELLS(ch); spell; spell = spell->next)
          if (is_abbrev(buf2, spell->name)) {
            spirit = spell->type;
            break;
          }
        if (!spell) {
          if (*buf2)
            send_to_char(ch, "You don't know a spell called '%s' to bond.\r\n", buf2);
          else
            send_to_char(ch, "You need to specify the spell you want to bond %s for.\r\n", GET_OBJ_NAME(obj));
          return;
        }
        if (GET_FOCUS_TYPE(obj) == FOCI_SUSTAINED && spells[spirit].duration != SUSTAINED) {
          send_to_char("You don't need to bond a sustaining focus for this spell.\r\n", ch);
          return;
        }
      }
      if (PLR_FLAGGED(ch, PLR_NOT_YET_AUTHED)) {
        if (GET_FORCE_POINTS(ch) < karma) {
          send_to_char(ch, "You don't have enough force points to bond that (Need %d). You can get more force points by returning to the talismonger or the spell trainers and typing ##^WLEARN FORCE^n.\r\n", karma);
          return;
        }
        GET_FORCE_POINTS(ch) -= karma;
        GET_FOCUS_BOND_TIME_REMAINING(obj) = 1;
      } else {
        if (GET_KARMA(ch) < karma * 100) {
          send_to_char(ch, "You don't have enough karma to bond that (Need %d).\r\n", karma);
          return;
        }
        GET_KARMA(ch) -= karma * 100;
        GET_FOCUS_BOND_TIME_REMAINING(obj) = GET_FOCUS_FORCE(obj) * 60;
      }
      GET_FOCUS_BONDED_TO(obj) = GET_IDNUM(ch);
      GET_FOCUS_BONDED_SPIRIT_OR_SPELL(obj) = spirit;
      GET_FOCUS_TRADITION(obj) = GET_TRADITION(ch) == TRAD_HERMETIC ? 1 : 0;

#ifdef ACCELERATE_FOR_TESTING
      GET_FOCUS_BOND_TIME_REMAINING(obj) = GET_FOCUS_FORCE(obj);
#endif

      if (access_level(ch, LVL_BUILDER)) {
        send_to_char(ch, "You use your staff powers to greatly accelerate the bonding ritual.\r\n");
        GET_FOCUS_BOND_TIME_REMAINING(obj) = 1;
      }


      send_to_char(ch, "You begin the ritual to bond %s.\r\n", GET_OBJ_NAME(obj));
      act("$n begins a ritual to bond $p.", TRUE, ch, obj, 0, TO_ROOM);
      AFF_FLAGS(ch).SetBit(AFF_BONDING);
      ch->char_specials.programming = obj;
      return;
    }
  } else
    send_to_char(ch, "You cannot bond %s.\r\n", GET_OBJ_NAME(obj));
}

ACMD(do_release)
{
  if (GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  struct sustain_data *sust = NULL;
  two_arguments(argument, buf, buf1);
  int i = 0;
  if (is_abbrev(buf, "spirit") || is_abbrev(buf, "elemental")) {
    if (GET_ASPECT(ch) == ASPECT_SORCERER || !GET_SKILL(ch, SKILL_CONJURING)) {
      send_to_char("You don't have the ability to do that.\r\n", ch);
    }
    if (!GET_SPIRIT(ch)) {
      send_to_char(ch, "You don't have any %s bound to you.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elementals" : "spirits");
      return;
    }
    int i;
    if (!(i = atoi(buf1)) || i > GET_NUM_SPIRITS(ch)) {
      send_to_char(ch, "Which %s do you wish to release from your services?\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
      return;
    }
    rnum_t real_mob;
    for (struct spirit_data *spirit = GET_SPIRIT(ch); spirit; spirit = spirit->next) {
      if (--i == 0) {
        if (GET_TRADITION(ch) == TRAD_HERMETIC) {
          send_to_char(ch, "You release %s from its obligations and it departs to the metaplanes.\r\n",
                       (real_mob = real_mobile(elements[spirit->type].vnum)) >= 0 ? GET_NAME(&mob_proto[real_mob]) : "an elemental");
        }
        else {
          send_to_char(ch, "You release %s from its obligations and it departs to the metaplanes.\r\n",
                       (real_mob = real_mobile(spirits[spirit->type].vnum)) >= 0 ? GET_NAME(&mob_proto[real_mob]) : "a spirit");
        }
        GET_ELEMENTALS_DIRTY_BIT(ch) = TRUE;
        delete_spirit_or_elemental_from_entry(ch, spirit);
        return;
      }
    }
  } else if (is_abbrev(buf, "all")) {
    end_all_spells_cast_BY_ch(ch, false);
    send_to_char("OK.\r\n", ch);
    return;
  } else if ((i = atoi(buf)) > 0) {
    if (i > GET_SUSTAINED_NUM(ch))
      send_to_char("You don't have that many spells sustained.\r\n", ch);
    else {
      for (sust = GET_SUSTAINED(ch); sust; sust = sust->next)
        if (sust->is_caster_record && --i == 0)
          break;
      end_sustained_spell(ch, sust);
    }
    return;
  }
  send_to_char("You'll want to specify an spell number, an elemental/spirit number, or 'all'. HELP RELEASE for more.\r\n", ch);
}

ACMD(do_cast)
{
  struct room_data *in_room = get_ch_in_room(ch);

  if (GET_ASPECT(ch) == ASPECT_CONJURER || GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE || !GET_SKILL(ch, SKILL_SORCERY)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }

  if (ROOM_FLAGGED(in_room, ROOM_NOMAGIC)) {
    send_to_char("The mana here refuses to heed your call.\r\n", ch);
    return;
  }

  int force = 0;
  char spell_name[120], tokens[MAX_STRING_LENGTH], *s;
  struct spell_data *spell;

  if (!*argument) {
    send_to_char("Cast what spell?\r\n", ch);
    return;
  }

  strcpy(tokens, argument);
  if ((strtok(tokens, "\"") && (s = strtok(NULL, "\"")))
      || (strtok(tokens, "'") && (s = strtok(NULL, "'")))) {
    strcpy(spell_name, s);
    if ((s = strtok(NULL, "\0"))) {
      skip_spaces(&s);
      strcpy(buf1, s);
    } else
      *buf1 = '\0';
    one_argument(argument, buf);
    force = atoi(buf);
  } else {
    half_chop(argument, buf, buf1, sizeof(buf1));
    if (!(force = atoi(buf))) {
      strcpy(spell_name, buf);
    } else {
      half_chop(buf1, buf2, buf3, sizeof(buf3));
      strlcpy(buf1, buf3, sizeof(buf1));
      strlcpy(spell_name, buf2, sizeof(spell_name));
    }
  }

  for (spell = GET_SPELLS(ch); spell; spell = spell->next)
    if (is_abbrev(spell_name, spell->name) && !(!str_cmp(spell_name, "heal") && spell->type == SPELL_HEALTHYGLOW))
      break;

  if (!spell) {
    send_to_char(ch, "You don't know a spell called '%s'.\r\n", spell_name);
    return;
  }

  if (!force)
    force = spell->force;
  else if (force > spell->force) {
    send_to_char(ch, "You don't know '%s' at that high a force.\r\n", spell_name);
    return;
  }

  if (force < 0) {
    send_to_char("Spell force must be greater than zero!\r\n", ch);
    return;
  }

  if (spells[spell->type].physical && IS_PROJECT(ch)) {
    send_to_char("You can't cast physical spells on the astral plane.\r\n", ch);
    return;
  }

  // Restrictions for the houseruled ritual spell system.
  if (subcmd == SCMD_RITUAL_CAST) {
    set_up_ritualcast(ch, in_room, spell, force);
    return;
  }

  if (CH_IN_COMBAT(ch)) {
    if (ch->squeue) {
      if (ch->squeue->arg)
        delete [] ch->squeue->arg;
      delete ch->squeue;
      ch->squeue = NULL;
    }
    ch->squeue = new spell_queue;
    ch->squeue->spell = spell->type;
    ch->squeue->sub = spell->subtype;
    ch->squeue->force = force;
    ch->squeue->arg = str_dup(buf1);
  } else cast_spell(ch, spell->type, spell->subtype, force, buf1);

}

ACMD(do_conjure)
{
  if (GET_ASPECT(ch) == ASPECT_SORCERER || GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE || !GET_SKILL(ch, SKILL_CONJURING)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  if (IS_WORKING(ch)) {
    send_to_char(TOOBUSY, ch);
    return;
  }
  if (!can_take_exclusive_magical_action(ch, "conjuring")) {
    // message was sent in function
    return;
  }
  if (ch->in_veh) {
    send_to_char("There is not enough room to conjure in here.\r\n", ch);
    return;
  }
  if (IS_PROJECT(ch)) {
    send_to_char("You cannot conjure while projecting.\r\n", ch);
    return;
  }
  if (get_ch_in_room(ch)->peaceful || ROOM_FLAGGED(ch->in_room, ROOM_NOMAGIC)) {
    send_to_char("You can't conjure here.\r\n", ch);
    return;
  }
  int force, spirit = 0;
  two_arguments(argument, buf, buf1);
  if (!(force = atoi(buf))) {
    send_to_char("What force do you wish to conjure at?\r\n", ch);
    return;
  }
  if (force > (GET_MAG(ch) / 100) * 2) {
    send_to_char(ch, "You can't conjure %s of force more than twice your magic rating.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "an elemental" : "a spirit");
    return;
  }
  if (GET_TRADITION(ch) == TRAD_HERMETIC) {
    if (GET_NUM_SPIRITS(ch) >= GET_CHA(ch)) {
      send_to_char(ch, "You can't conjure any more elementals-- you can have a maximum of %d.\r\n", GET_CHA(ch));
      return;
    }
    for (spirit = 0; spirit < NUM_ELEMENTS; spirit++)
      if (is_abbrev(buf1, elements[spirit].name))
        break;
    if (spirit == NUM_ELEMENTS) {
      send_to_char("You must specify one of Earth, Air, Fire, or Water.\r\n", ch);
      return;
    }

    // Restrict elemental by aspect.
    if (GET_ASPECT(ch)) {
      switch (GET_ASPECT(ch)) {
        case ASPECT_ELEMFIRE:
          if (spirit != ELEM_FIRE) {
            send_to_char("Your aspect only lets you conjure fire elementals.\r\n", ch);
            return;
          }
          break;
        case ASPECT_ELEMWATER:
          if (spirit != ELEM_WATER) {
            send_to_char("Your aspect only lets you conjure water elementals.\r\n", ch);
            return;
          }
          break;
        case ASPECT_ELEMAIR:
        if (spirit != ELEM_AIR) {
          send_to_char("Your aspect only lets you conjure air elementals.\r\n", ch);
          return;
        }
          break;
        case ASPECT_ELEMEARTH:
        if (spirit != ELEM_EARTH) {
          send_to_char("Your aspect only lets you conjure earth elementals.\r\n", ch);
          return;
        }
          break;
      }
    }

    bool library = FALSE, circle = FALSE;
    struct obj_data *obj;
    FOR_ITEMS_AROUND_CH(ch, obj)
      if (GET_OBJ_TYPE(obj) == ITEM_MAGIC_TOOL) {
        if (GET_OBJ_VAL(obj, 0) == TYPE_LIBRARY_CONJURE) {
          if (GET_OBJ_VAL(obj, 1) < force) {
            send_to_char(ch, "Your library isn't of a high enough rating to conjure that elemental. The maximum you can conjure with %s is %d.\r\n", decapitalize_a_an(GET_OBJ_NAME(obj)), GET_OBJ_VAL(obj, 1));
            return;
          }
          library = TRUE;
        } else if (GET_OBJ_VAL(obj, 0) == TYPE_CIRCLE && !GET_OBJ_VAL(obj, 9)) {
          if (GET_OBJ_VAL(obj, 1) < force) {
            send_to_char(ch, "Your hermetic circle isn't of a high enough rating to conjure that elemental. The maximum you can conjure with it is %d.\r\n", GET_OBJ_VAL(obj, 1));
            return;
          } else if (GET_OBJ_VAL(obj, 2) != spirit) {
            send_to_char("That circle is for a different type of elemental.\r\n", ch);
            return;
          }
          circle = TRUE;
        }
      }
    if (!circle || !library) {
      send_to_char("You need a conjuring library and a hermetic circle to conjure spirits.\r\n", ch);
      return;
    }
    for (obj = ch->carrying; obj; obj = obj->next_content)
      if (GET_OBJ_TYPE(obj) == ITEM_MAGIC_TOOL && GET_OBJ_VAL(obj, 0) == TYPE_SUMMONING) {
        if (GET_OBJ_COST(obj) < force * 1000) {
          send_to_char("You don't have enough materials to summon at that high a force.\r\n", ch);
          return;
        } else
          break;
      }
    if (!obj) {
      send_to_char("You need to be carrying conjuring materials to conjure an elemental.\r\n", ch);
      return;
    }
    AFF_FLAGS(ch).SetBit(AFF_CONJURE);
    ch->char_specials.conjure[0] = spirit;
    ch->char_specials.conjure[1] = force;
    if (GET_LEVEL(ch) > 1) {
      send_to_char(ch, "You use your staff powers to greatly accelerate the conjuring process.\r\n");
      ch->char_specials.conjure[2] = 1;
    } else {
#ifdef ACCELERATE_FOR_TESTING
      ch->char_specials.conjure[2] = 1;
#else
      ch->char_specials.conjure[2] = 20;
#endif
    }
    // Max tracking for PROGRESS command.
    ch->char_specials.conjure[3] = ch->char_specials.conjure[2];
    ch->char_specials.programming = obj;
    send_to_char(ch, "You begin to conjure a %s elemental.\r\n", elements[spirit].name);
  } else {
    if (GET_NUM_SPIRITS(ch)) {
      send_to_char("You already have summoned a nature spirit.\r\n", ch);
      return;
    }
    for (spirit = 0; spirit < NUM_SPIRITS; spirit++)
      if (is_abbrev(buf1, spirits[spirit].name))
        break;
    if (spirit == NUM_SPIRITS) {
      strcpy(buf, "Which spirit do you wish to conjure? In your currently-selected domain, you can conjure:");

      if (GET_DOMAIN(ch) == SPIRIT_SPECIAL_DOMAIN_SKY) {
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s, %s, %s", 
                 spirits[SPIRIT_MIST].name,
                 spirits[SPIRIT_STORM].name,
                 spirits[SPIRIT_WIND].name);
      } else {
        bool have_sent_text = FALSE;
        for (spirit = 0; spirit < NUM_SPIRITS; spirit++) {
          if (GET_DOMAIN(ch) == spirit) {
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "%s %s", have_sent_text ? "," : "", spirits[spirit].name);
            have_sent_text = TRUE;
          }
        }
      }
      send_to_char(ch, "%s\r\n", buf);
      return;
    }

    switch (spirit) {
      case SPIRIT_MIST:
      case SPIRIT_STORM:
      case SPIRIT_WIND:
        if (GET_DOMAIN(ch) != SPIRIT_SPECIAL_DOMAIN_SKY) {
          send_to_char(ch, "You aren't in the correct domain to conjure %s spirits. You must be in the Sky domain.\r\n", spirits[spirit].name);
          return;
        }
        break;
      default:
        if (GET_DOMAIN(ch) != spirit) {
          send_to_char(ch, "You must be in the %s domain to conjure related spirits.\r\n", spirits[spirit].name);
          return;
        }
        break;
    }

    // Calculate the skill and TN used.
    int skill = GET_SKILL(ch, SKILL_CONJURING);
    int target = force;
    totem_bonus(ch, CONJURING, spirit, target, skill);

    // Aspected shamanists can only conjure things that their totem gives them a bonus to.
    if (GET_ASPECT(ch) == ASPECT_SHAMANIST && skill <= GET_SKILL(ch, SKILL_CONJURING)) {
      send_to_char("Your totem will not let you conjure that spirit!\r\n", ch);
      return;
    }

    // Apply power site / background count bonus or penalty.
    if (ch->in_room->background[CURRENT_BACKGROUND_TYPE] == AURA_POWERSITE)
      skill += GET_BACKGROUND_COUNT(ch->in_room);
    else
      target += GET_BACKGROUND_COUNT(ch->in_room);

    // Modify the skill rating by foci.
    bool used_spirit_focus = FALSE, used_power_focus = FALSE;
    for (int i = 0; i < NUM_WEARS; i++) {
      struct obj_data *eq = GET_EQ(ch, i);

      if (!eq || GET_OBJ_TYPE(eq) != ITEM_FOCUS)
        continue;

      if (!used_spirit_focus
          && GET_FOCUS_TYPE(eq) == FOCI_SPIRIT
          && focus_is_usable_by_ch(eq, ch)
          && GET_FOCUS_BONDED_SPIRIT_OR_SPELL(eq) == ch->char_specials.conjure[0]
          && GET_FOCUS_ACTIVATED(eq))
      {
        used_spirit_focus = TRUE;
        skill += GET_FOCUS_FORCE(eq);
      }

      else if (!used_power_focus
               && GET_FOCUS_TYPE(eq) == FOCI_POWER
               && focus_is_usable_by_ch(eq, ch)
               && GET_FOCUS_ACTIVATED(eq))
      {
        used_power_focus = TRUE;
        skill += GET_FOCUS_FORCE(eq);
      }
    }


    // Modify the TN for wound penalties and sustains.
    strlcpy(buf3, "", sizeof(buf3)); strlcpy(buf2, "", sizeof(buf2));
    target += damage_modifier(ch, buf3, sizeof(buf3)) + sustain_modifier(ch, buf2, sizeof(buf2));
    snprintf(buf, sizeof(buf), "Sustain: %s\r\nWound modifiers: %s", buf3, buf2);
    act(buf, FALSE, ch, 0, 0, TO_ROLLS);

    int success = success_test(skill, target);
    if (!conjuring_drain(ch, force) && AWAKE(ch)) {
      if (success < 1)
        send_to_char("You fail to conjure forth that spirit.\r\n", ch);
      else {
        struct spirit_data *spirdata = new spirit_data;
        spirdata->type = spirit;
        spirdata->force = force;
        spirdata->id = number(0, 1000);
        spirdata->services = success;
        spirdata->called = TRUE;
        spirdata->next = GET_SPIRIT(ch);
        GET_SPIRIT(ch) = spirdata;
        GET_NUM_SPIRITS(ch)++;
        GET_ELEMENTALS_DIRTY_BIT(ch) = TRUE;
        struct char_data *mob = create_elemental(ch, spirit, force, spirdata->id, TRAD_SHAMANIC);
        send_to_char("The spirit hears your call and comes forth from the metaplanes.\r\n", ch);
        act("$n fades into existance on the astral plane.", TRUE, mob, 0, 0, TO_ROOM);

        AFF_FLAGS(ch).SetBit(AFF_GROUP);
        AFF_FLAGS(mob).SetBit(AFF_GROUP);

        // this counter is doubled because it gets decremented at both sunrise and sunset
        GET_SPARE2(mob) = NUMBER_OF_IG_DAYS_FOR_SPIRIT_TO_LAST * 2;
      }
    }
  }
}

ACMD(do_spells)
{
  // Conjurers cannot cast spells.
  FAILURE_CASE_PRINTF(GET_ASPECT(ch) == ASPECT_CONJURER, "%ss don't have the aptitude for spells.", aspect_names[GET_ASPECT(ch)]);

  // Adepts and Mundanes cannot cast spells.
  FAILURE_CASE_PRINTF(GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE,
                      "%ss don't have the aptitude for spells.", 
                      tradition_names[(int) GET_TRADITION(ch)]);

  // Character has no spells known.
  FAILURE_CASE(!GET_SPELLS(ch), "You don't know any spells.");

  // Character knows spells. List them.
  send_to_char("You know the following spells:\r\n", ch);
  for (struct spell_data *spell = GET_SPELLS(ch); spell; spell = spell->next) {
    send_to_char(ch, "%-50s Category: %12s Force: %d\r\n", 
                 compose_spell_name(spell->type, spell->subtype),
                 spell_category[spells[spell->type].category],
                 spell->force);
  }
}

ACMD(do_forget)
{
  FAILURE_CASE(IS_NPC(ch), "NPCs can't use this command.");

  if (!PLR_FLAGGED(ch, PLR_NOT_YET_AUTHED)) {
    FAILURE_CASE(!GET_PLAYER_MEMORY(ch), "You haven't remembered any PCs yet.");

    skip_spaces(&argument);

    // Opposite of REMEMBER command.
    for (struct remem *temp = GET_PLAYER_MEMORY(ch), *prev = NULL; temp; temp = temp->next) {
      if (!str_cmp(argument, temp->mem)) {
        send_to_char(ch, "You forget %s.\r\n", temp->mem);

        // Remove entry from the list.
        if (prev) {
          prev->next = temp->next;
        } else {
          GET_PLAYER_MEMORY(ch) = temp->next;
        }

        // Purge the memory contents.
        DELETE_AND_NULL_ARRAY(temp->mem);

        // Delete the entry itself.
        delete [] temp;

        GET_MEMORY_DIRTY_BIT(ch) = TRUE;
        return;
      }

      prev = temp;
    }
    send_to_char("Syntax: FORGET <full remembered name of PC>\r\n", ch);
    send_to_char("You have memory of the following PCs:\r\n", ch);
    for (struct remem *temp = GET_PLAYER_MEMORY(ch); temp; temp = temp->next)
      send_to_char(ch, " %s^n\r\n", temp->mem);
    return;
  }

  // In chargen, this lets you forget spells and refund the points.
  FAILURE_CASE(!GET_SPELLS(ch), "You don't have any spells to forget.");
  skip_spaces(&argument);

  for (struct spell_data *spell = GET_SPELLS(ch); spell; spell = spell->next)
   if (is_abbrev(argument, spell->name)) {
     struct spell_data *temp;

     send_to_char(ch, "You forget %s and receive a refund of %d force points.\r\n", spell->name, spell->force);
     GET_FORCE_POINTS(ch) += spell->force;

     REMOVE_FROM_LIST(spell, GET_SPELLS(ch), next);
     delete spell;

     GET_SPELLS_DIRTY_BIT(ch) = TRUE;
     return;
   }
}

ACMD(do_learn)
{
  if (GET_ASPECT(ch) == ASPECT_CONJURER || GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE || !GET_SKILL(ch, SKILL_SORCERY)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  two_arguments(argument, buf, buf1);
  struct obj_data *obj = ch->carrying;
  struct spell_data *spell = NULL;
  int force, oldforce = 0;
  if (!*buf) {
    send_to_char("What spell formula would you like to learn from?\r\n", ch);
    return;
  }

  if (!(obj = get_obj_in_list_vis(ch, buf, ch->carrying))) {
    send_to_char(ch, "You're not carrying any '%s' to learn from.\r\n", buf);
    return;
  }
  if (GET_OBJ_TYPE(obj) != ITEM_SPELL_FORMULA) {
    send_to_char(ch, "%s doesn't contain a spell formula to learn.\r\n", capitalize(GET_OBJ_NAME(obj)));
    return;
  }
  if (GET_OBJ_TIMER(obj) <= -2) {
    send_to_char(ch, "The spell design on %s isn't complete.\r\n", GET_OBJ_NAME(obj));
    return;
  }
  if ((GET_TRADITION(ch) == TRAD_HERMETIC && GET_OBJ_VAL(obj, 2)) || (GET_TRADITION(ch) == TRAD_SHAMANIC && !GET_OBJ_VAL(obj, 2))) {
    send_to_char(ch, "You don't understand the formula written on %s-- seems like it's for another tradition of magic.\r\n", GET_OBJ_NAME(obj));
    return;
  }
  if (!*buf2 || !atoi(buf1))
    force = GET_SPELLFORMULA_FORCE(obj);
  else
    force = MIN(GET_SPELLFORMULA_FORCE(obj), atoi(buf1));

  if (force <= 0) {
    send_to_char("You can't learn a spell below force 1.\r\n", ch);
    
    if (GET_SPELLFORMULA_FORCE(obj) <= 0) {
      mudlog_vfprintf(ch, LOG_SYSLOG, "SYSERR: Got a spell formula with force %d (%s / %ld)", force, GET_OBJ_NAME(obj), GET_OBJ_VNUM(obj));
    }
    
    return;
  }

  for (spell = GET_SPELLS(ch); spell; spell = spell->next)
    if (spell->type == GET_SPELLFORMULA_SPELL(obj) && spell->subtype == GET_SPELLFORMULA_SUBTYPE(obj)) {
      if (spell->force >= force) {
        send_to_char(ch, "You already know %s at an equal or higher force.\r\n", spells[GET_SPELLFORMULA_SPELL(obj)].name);
        return;
      } else {
        oldforce = spell->force;
        break;
      }
    }
  int required_karma = (force  - oldforce) * 100;
  if (GET_KARMA(ch) < required_karma) {
    send_to_char(ch, "You don't have enough karma to learn this spell at that force! You need %.2f.\r\n", ((float) required_karma) / 100);
    return;
  }
  if ((GET_ASPECT(ch) == ASPECT_ELEMFIRE && spells[GET_OBJ_VAL(obj, 1)].category != COMBAT) ||
      (GET_ASPECT(ch) == ASPECT_ELEMEARTH && spells[GET_OBJ_VAL(obj, 1)].category != MANIPULATION) ||
      (GET_ASPECT(ch) == ASPECT_ELEMWATER && spells[GET_OBJ_VAL(obj, 1)].category != ILLUSION) ||
      (GET_ASPECT(ch) == ASPECT_ELEMAIR && spells[GET_OBJ_VAL(obj, 1)].category != DETECTION)) {
    send_to_char("Glancing over the formula, you realize you can't bind mana in that fashion.\r\n", ch);
    return;
  }
  if (GET_ASPECT(ch) == ASPECT_SHAMANIST) {
    int skill = 0, target = 0;
    totem_bonus(ch, SPELLCASTING, GET_SPELLFORMULA_SPELL(obj), target, skill);
    if (skill < 1) {
      send_to_char(ch, "%s forbids you from learning this spell.\r\n", totem_types[GET_TOTEM(ch)]);
      return;
    }
  }
  struct obj_data *library = ch->in_veh ? ch->in_veh->contents : ch->in_room->contents;
  int library_level = 0;
  for (;library; library = library->next_content) {
    if (GET_OBJ_TYPE(library) == ITEM_MAGIC_TOOL
        && ((GET_TRADITION(ch) == TRAD_SHAMANIC
            && GET_OBJ_VAL(library, 0) == TYPE_LODGE && GET_OBJ_VAL(library, 3) == GET_IDNUM(ch))
        || (GET_TRADITION(ch) == TRAD_HERMETIC && GET_OBJ_VAL(library, 0) == TYPE_LIBRARY_SPELL))) {
      if (GET_OBJ_VAL(library, 1) >= force) {
        break;
      } else {
        library_level = MAX(GET_OBJ_VAL(library, 1), library_level);
      }
    }
  }
  if (!library) {
    if (library_level)
      send_to_char(ch, "Your tools aren't a high enough rating to learn from %s. It's rating %d, but you only have a rating %d.",
                   GET_OBJ_NAME(obj), force, library_level);
    else
      send_to_char(ch, "You don't have the right tools here to learn that spell. You need a rating-%d (or higher) %s.\r\n",
                   force, GET_TRADITION(ch) == TRAD_HERMETIC ? "library" : "lodge");
    return;
  }
  if (GET_TRADITION(ch) == TRAD_SHAMANIC && GET_OBJ_VAL(library, 9)) {
    send_to_char("You need to finish building that lodge before you can use it.\r\n", ch);
    return;
  }
  int skill = GET_SKILL(ch, SKILL_SORCERY);
  if (GET_TRADITION(ch) == TRAD_SHAMANIC) {
    int target = 0;
    totem_bonus(ch, SPELLCASTING, GET_SPELLFORMULA_SPELL(obj), target, skill);
  } else if (GET_TRADITION(ch) == TRAD_HERMETIC && GET_SPIRIT(ch)) {
    for (struct spirit_data *spir = GET_SPIRIT(ch); spir && skill == GET_SKILL(ch, SKILL_SORCERY); spir = spir->next)
      if (spir->called) {
        struct char_data *spirit = find_spirit_by_id(spir->id, GET_IDNUM(ch));

        if (!spirit) {
          mudlog_vfprintf(ch, LOG_SYSLOG, "SYSERR: spir->called true for elemental %d, but no matching char found!", spir->id);
          continue;
        }
        if (MOB_FLAGS(spirit).IsSet(MOB_STUDY)) {
          switch(spir->type) {
          case ELEM_FIRE:
            if (spells[GET_OBJ_VAL(obj, 1)].category == COMBAT) {
              skill += spir->force;
              MOB_FLAGS(spirit).RemoveBit(MOB_STUDY);
            }
            break;
          case ELEM_WATER:
            if (spells[GET_OBJ_VAL(obj, 1)].category == ILLUSION) {
              skill += spir->force;
              MOB_FLAGS(spirit).RemoveBit(MOB_STUDY);
            }
            break;
          case ELEM_AIR:
            if (spells[GET_OBJ_VAL(obj, 1)].category == DETECTION) {
              skill += spir->force;
              MOB_FLAGS(spirit).RemoveBit(MOB_STUDY);
            }
            break;
          case ELEM_EARTH:
            if (spells[GET_OBJ_VAL(obj, 1)].category == MANIPULATION) {
              skill += spir->force;
              MOB_FLAGS(spirit).RemoveBit(MOB_STUDY);
            }
            break;
          }
          elemental_fulfilled_services(ch, spirit, spir);
          break;
        }
      }
  }

#ifdef MUST_PASS_TEST_TO_LEARN_SPELL
  // Roll to see if you succeed.
  int successes = success_test(skill, force * 2 + modify_target(ch));
  if (successes == 0) {
    // Standard failure.
    send_to_char("You can't get your head around how to cast that spell.\r\n", ch);
    WAIT_STATE(ch, FAILED_SPELL_LEARNING_WAIT_STATE);
    return;
  } else if (successes < 0) {
    // Botched it!
    send_to_char("You attempt to form mana into the proper shape to practice the spell, but it feeds back and lashes out at your psyche.\r\n", ch);
    if (!damage(ch, ch, 1, TYPE_SUFFERING, MENTAL)) {
      WAIT_STATE(ch, FAILED_SPELL_LEARNING_WAIT_STATE * 3);
    }
    return;
  }
#endif

  // Success! Learn the spell.
  if (spell) {
    struct spell_data *temp;
    REMOVE_FROM_LIST(spell, GET_SPELLS(ch), next);
    delete spell;
    spell = NULL;
  }
  GET_KARMA(ch) -= required_karma;
  spell = new spell_data;
  spell->name = str_dup(compose_spell_name(GET_SPELLFORMULA_SPELL(obj), GET_SPELLFORMULA_SUBTYPE(obj)));
  spell->type = GET_SPELLFORMULA_SPELL(obj);
  spell->subtype = GET_SPELLFORMULA_SUBTYPE(obj);
  spell->force = force;
  spell->next = GET_SPELLS(ch);
  GET_SPELLS(ch) = spell;
  send_to_char(ch, "You spend %.2f karma and learn %s.\r\n", ((float) required_karma) / 100, spell->name);
  extract_obj(obj);
  GET_SPELLS_DIRTY_BIT(ch) = TRUE;
}

ACMD(do_elemental)
{
  if (GET_ASPECT(ch) == ASPECT_SORCERER || GET_TRADITION(ch) == TRAD_MUNDANE || GET_TRADITION(ch) == TRAD_ADEPT || !GET_SKILL(ch, SKILL_CONJURING)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  if (!GET_NUM_SPIRITS(ch)) {
    send_to_char(ch, "You don't have any %s bound to you.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elementals" : "spirits");
    return;
  }
  int i = 1, real_mob;
  snprintf(buf, sizeof(buf), "You currently have the following %s bound:\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elementals" : "spirits");
  for (struct spirit_data *elem = GET_SPIRIT(ch); elem; elem = elem->next, i++) {
    if (GET_TRADITION(ch) == TRAD_SHAMANIC)
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "%d) %-30s (Force %d) Services %d\r\n",
               i,
               (real_mob = real_mobile(spirits[elem->type].vnum)) >= 0 ? GET_NAME(&mob_proto[real_mob]) : "a spirit",
               elem->force, elem->services);
    else
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "%d) %-30s (Force %d [id %d]) Services: %d%10s\r\n",
               i,
               (real_mob = real_mobile(elements[elem->type].vnum)) >= 0 ? GET_NAME(&mob_proto[real_mob]) : "an elemental",
               elem->force,
               elem->id,
               elem->services,
               elem->called ? " Present" : " ");
  }
  send_to_char(buf, ch);
}

ACMD(do_banish)
{
  if (GET_ASPECT(ch) == ASPECT_SORCERER || GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE || !GET_SKILL(ch, SKILL_CONJURING)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  if (!can_take_exclusive_magical_action(ch, "banish")) {
    // message was sent in function
    return;
  }
  if (AFF_FLAGGED(ch, AFF_BANISH)) {
    if (GET_EXTRA(ch)) {
      if (FIGHTING(ch)) {
        act("You give up trying to banish $n.", FALSE, FIGHTING(ch), 0, ch, TO_VICT);
        AFF_FLAGS(FIGHTING(ch)).RemoveBit(AFF_BANISH);
      }
      stop_fighting(ch);
      AFF_FLAGS(ch).RemoveBit(AFF_BANISH);
    } else
      send_to_char(ch, "Try as you might, you can't wrest your mind away!\r\n");
    return;
  }
  struct char_data *mob;
  skip_spaces(&argument);
  if (!(mob = get_char_room_vis(ch, argument))) {
    send_to_char(ch, "Attempt to banish which %s?\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    return;
  }
  if (GET_RACE(mob) != RACE_SPIRIT && GET_RACE(mob) != RACE_ELEMENTAL && GET_RACE(mob) != RACE_PC_CONJURED_ELEMENTAL) {
    send_to_char("You can only banish a nature spirit or elemental.\r\n", ch);
    return;
  }
  WAIT_STATE(ch, OFFENSIVE_SPELL_WAIT_STATE_TIME);
  stop_fighting(ch);
  stop_fighting(mob);
  set_fighting(ch, mob);
  set_fighting(mob, ch);
  AFF_FLAGS(ch).SetBit(AFF_BANISH);
  AFF_FLAGS(mob).SetBit(AFF_BANISH);
  send_to_char(ch, "You begin attempting to banish %s.\r\n", GET_NAME(mob));
  act("$n begins attempting to banish $N.", FALSE, ch, 0, mob, TO_ROOM);
  GET_EXTRA(ch) = 1;
  GET_EXTRA(mob) = 0;
}

bool spirit_can_perform(int type, int order, int tradition)
{
  if (order == SERV_MATERIALIZE || order == SERV_DEMATERIAL || order == SERV_ATTACK)
    return TRUE;
  if (tradition == TRAD_HERMETIC) {
    if (order == SERV_ENGULF || order == SERV_APPEAR || order == SERV_SORCERY || order == SERV_STUDY || order == SERV_SUSTAIN || order == SERV_LEAVE)
      return TRUE;
    switch (type) {
    case ELEM_FIRE:
      if (order == SERV_FLAMEAURA || order == SERV_GUARD || order == SERV_FLAMETHROWER)
        return TRUE;
      break;
    case ELEM_AIR:
      if (order == SERV_MOVEMENT || order == SERV_BREATH || order == SERV_PSYCHOKINESIS)
        return TRUE;
      break;
    case ELEM_WATER:
    case ELEM_EARTH:
      if (order == SERV_MOVEMENT)
        return TRUE;
      break;
    }
  } else {
    if ((type != SPIRIT_STORM && type != SPIRIT_DESERT) && order == SERV_ACCIDENT)
      return TRUE;
    if ((type != SPIRIT_LAKE && type != SPIRIT_WIND) && order == SERV_CONCEAL)
      return TRUE;
    if (type != SPIRIT_STORM && order == SERV_GUARD)
      return TRUE;
    if ((type != SPIRIT_FOREST && type != SPIRIT_STORM && type != SPIRIT_MIST) && order == SERV_SEARCH)
      return TRUE;
    switch(type) {
    case SPIRIT_CITY:
      if (order == SERV_CONFUSION || order == SERV_FEAR)
        return TRUE;
      break;
    case SPIRIT_FIELD:
      break;
    case SPIRIT_HEARTH:
      if (order == SERV_CONFUSION)
        return TRUE;
      break;
    case SPIRIT_DESERT:
      if (order == SERV_MOVEMENT)
        return TRUE;
      break;
    case SPIRIT_FOREST:
      if (order == SERV_CONFUSION || order == SERV_FEAR)
        return TRUE;
      break;
    case SPIRIT_MOUNTAIN:
    case SPIRIT_PRAIRIE:
      if (order == SERV_MOVEMENT)
        return TRUE;
      break;
    case SPIRIT_MIST:
      if (order == SERV_CONFUSION || order == SERV_MOVEMENT)
        return TRUE;
      break;
    case SPIRIT_STORM:
      if (order == SERV_CONFUSION || order == SERV_FEAR)
        return TRUE;
      break;
    case SPIRIT_WIND:
      if (order == SERV_CONFUSION || order == SERV_MOVEMENT)
        return TRUE;
      break;
    case SPIRIT_LAKE:
      if (order == SERV_ENGULF || order == SERV_FEAR || order == SERV_MOVEMENT)
        return TRUE;
      break;
    case SPIRIT_RIVER:
      if (order == SERV_ENGULF || order == SERV_FEAR || order == SERV_MOVEMENT)
        return TRUE;
      break;
    case SPIRIT_SEA:
      if (order == SERV_CONFUSION || order == SERV_ENGULF || order == SERV_MOVEMENT)
        return TRUE;
      break;
    case SPIRIT_SWAMP:
      if (order == SERV_BINDING || order == SERV_CONFUSION || order == SERV_ENGULF || order == SERV_FEAR ||
          order == SERV_MOVEMENT)
        return TRUE;
      break;
    }
  }
  return FALSE;
}

void make_spirit_power(struct char_data *spirit, struct char_data *tch, int type)
{
  int force = GET_LEVEL(spirit);
  if (type == CONFUSION)
    force /= 3;

  struct spirit_sustained *ssust = new spirit_sustained;
  ssust->type = type;
  ssust->is_caster_record = TRUE;
  ssust->target = tch;
  ssust->force = force;
  ssust->next = SPIRIT_SUST(spirit);
  SPIRIT_SUST(spirit) = ssust;
  ssust = new spirit_sustained;
  ssust->type = type;
  ssust->is_caster_record = FALSE;
  ssust->target = spirit;
  ssust->force = force;
  ssust->next = SPIRIT_SUST(tch);
  SPIRIT_SUST(tch) = ssust;
}

void stop_spirit_power(struct char_data *spirit, int type)
{
  struct spirit_sustained *temp;
  for (struct spirit_sustained *ssust = SPIRIT_SUST(spirit); ssust; ssust = ssust->next)
    if (ssust->type == type && ssust->is_caster_record == TRUE)
    {
      for (struct spirit_sustained *tsust = SPIRIT_SUST(ssust->target); tsust; tsust = tsust->next)
        if (tsust->type == type && tsust->target == spirit) {
          if (type == ENGULF) {
            if (IS_SPIRIT(spirit) || (IS_PC_CONJURED_ELEMENTAL(spirit) && GET_SPARE1(spirit) == ELEM_WATER)) {
              act("The water surrounding $n falls away and soaks into the ground almost instantly.", FALSE, ssust->target, 0, 0, TO_ROOM);
              send_to_char("The water surrounding you suddenly vanishes allowing you to gasp for breath!\r\n", ssust->target);
            } else {
              switch (GET_SPARE1(spirit)) {
              case ELEM_FIRE:
                act("The fire engulfing $n suddenly goes out.", FALSE, ssust->target, 0, 0, TO_ROOM);
                send_to_char("The water fire surrounding you suddenly vanishes!\r\n", ssust->target);
                break;
              case ELEM_EARTH:
                act("The dirt and rock engulfing $n suddenly bursts apart, covering everyone close by.", FALSE, ssust->target, 0, 0, TO_ROOM);
                send_to_char("The earth surrounding you suddenly bursts open, allowing you to gasp for air!\r\n", ssust->target);
                break;
              case ELEM_AIR:
                act("$n begins to gasp for breath as though $s was just choked.", FALSE, ssust->target, 0, 0, TO_ROOM);
                send_to_char("The mysterious force oppressing your lungs is suddenly gone!\r\n", ssust->target);
                break;
              }
            }
          } else if (type == CONFUSION)
            send_to_char("Your mind clears.\r\n", ssust->target);
          else if (type == CONCEAL)
            send_to_char("You suddenly feel very exposed.\r\n", ssust->target);
          else if (type == MOVEMENTUP || type == MOVEMENTDOWN)
            send_to_char("The force pushing you forward seems to lessen.\r\n", ssust->target);
          REMOVE_FROM_LIST(tsust, SPIRIT_SUST(ssust->target), next);
          delete tsust;
          break;
        }
      REMOVE_FROM_LIST(ssust, SPIRIT_SUST(spirit), next);
      delete ssust;
      break;
    }
}

POWER(spirit_appear)
{
  spiritdata->called = TRUE;
  spirit = create_elemental(ch, spiritdata->type, spiritdata->force, spiritdata->id, GET_TRADITION(ch));
  act("$n appears in the astral plane.", TRUE, spirit, 0, ch, TO_NOTVICT);
  send_to_char(ch, "%s heeds your call and arrives from the metaplanes ready to do your bidding.\r\n", CAP(GET_NAME(spirit)));
}

POWER(spirit_sorcery)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_sorcery!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  if (!MOB_FLAGS(spirit).IsSet(MOB_AIDSORCERY)) {
    spiritdata->services--;
    MOB_FLAGS(spirit).SetBit(MOB_AIDSORCERY);
    send_to_char(ch, "%s will now assist you in casting a spell next time it is able.\r\n", CAP(GET_NAME(spirit)));
  } else
    send_to_char(ch, "%s will already assist in spell casting next time it is able.\r\n", CAP(GET_NAME(spirit)));

}

POWER(spirit_study)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_study!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  if (!MOB_FLAGS(spirit).IsSet(MOB_STUDY)) {
    spiritdata->services--;
    MOB_FLAGS(spirit).SetBit(MOB_STUDY);
    send_to_char(ch, "%s will now assist you in studying a spell next time it is able.\r\n", CAP(GET_NAME(spirit)));
  } else
    send_to_char(ch, "%s will already assist you the next time it is able.\r\n", CAP(GET_NAME(spirit)));
}

POWER(spirit_sustain)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_sustain!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  struct sustain_data *sust;
  int i = atoi(arg);
  
  FAILURE_CASE_PRINTF(GET_SUSTAINED_NUM(spirit), "That %s is already sustaining a spell.", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  FAILURE_CASE_PRINTF(i <= 0, "Syntax: 'ORDER <%s> SUSTAIN <spell number from the AFFECT command>'", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  FAILURE_CASE_PRINTF(i > GET_SUSTAINED_NUM(ch), "You're only sustaining %d spell%s.", GET_SUSTAINED_NUM(ch), GET_SUSTAINED_NUM(ch) != 1 ? "s" : "");

  for (sust = GET_SUSTAINED(ch); sust; sust = sust->next)
    if (sust->is_caster_record && --i == 0)
      break;

  // Anti-crash.
  if (!sust) {
    mudlog("SYSERR: We would have crashed from a bad sustain!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Your elemental can't sustain that spell.\r\n", ch);
    return;
  }

  FAILURE_CASE(sust->focus || sust->spirit, "You aren't sustaining that spell yourself.");

  if (spiritdata->type < ELEM_EARTH || spiritdata->type > ELEM_WATER) {
    mudlog_vfprintf(ch, LOG_SYSLOG, "SYSERR: Unexpected elemental type %d in spirit_sustain.", spiritdata->type);
    send_to_char(ch, "Something went wrong with your elemental. Contact staff.\r\n");
    return;
  }

  FAILURE_CASE(spiritdata->type == ELEM_EARTH && spells[sust->spell].category != MANIPULATION, "Earth elementals can only sustain Manipulation spells.");
  FAILURE_CASE(spiritdata->type == ELEM_AIR && spells[sust->spell].category != DETECTION, "Air elementals can only sustain Detection spells.");
  FAILURE_CASE(spiritdata->type == ELEM_FIRE && spells[sust->spell].category != COMBAT, "Fire elementals can only sustain Combat spells.");
  FAILURE_CASE(spiritdata->type == ELEM_WATER && spells[sust->spell].category != ILLUSION, "Water elementals can only sustain Illusion spells.");
  FAILURE_CASE_PRINTF(spiritdata->force < sust->force, "%s can only sustain spells at force %d or lower.\r\n", CAP(GET_NAME(spirit)), spiritdata->force);

  sust->spirit = spirit;
  GET_SUSTAINED_FOCI(ch)++;
  GET_SUSTAINED_NUM(spirit)++;
  spiritdata->services--;
  GET_SUSTAINED(spirit) = sust;
  send_to_char(ch, "%s sustains %s for you.\r\n", CAP(GET_NAME(spirit)), spells[sust->spell].name);
}

POWER(spirit_accident)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_accident!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  struct char_data *tch = get_char_room_vis(spirit, arg);
  bool ignoring = FALSE;

  if (!tch)
    send_to_char("Use accident against which target?\r\n", ch);
  else if (tch == ch)
    send_to_char("You cannot target yourself with that power.\r\n", ch);
  else if (tch == spirit)
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || would_become_killer(ch, tch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_accident");
  } else {
    int success = success_test(MAX(GET_INT(tch), GET_QUI(tch)), GET_SPARE2(spirit));
    for (struct char_data *mob = spirit->in_room->people; mob; mob = mob->next_in_character_list)
      if (IS_NPC(mob) && (GET_RACE(mob) == RACE_SPIRIT || GET_RACE(mob) == RACE_ELEMENTAL || GET_RACE(mob) == RACE_PC_CONJURED_ELEMENTAL) &&
          MOB_FLAGGED(mob, MOB_SPIRITGUARD)) {
        success = 10;
        break;
      }
    if (success < 1) {
      act("$n trips and stumbles.", TRUE, tch, 0, 0, TO_ROOM);
      send_to_char(tch, "You trip and stumble!\r\n");
      GET_INIT_ROLL(tch) -= 10;
    } else {
      snprintf(buf, sizeof(buf), "%s fails to cause $N to have an accident.", CAP(GET_NAME(spirit)));
      act(buf, TRUE, ch, 0, tch, TO_CHAR);
    }
    spiritdata->services--;
  }
}

POWER(spirit_binding)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_binding!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  bool ignoring = FALSE;
  struct char_data *tch = get_char_room_vis(spirit, arg);

  if (!tch)
    send_to_char("Use binding against which target?\r\n", ch);
  else if (tch == spirit || tch == ch)
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || would_become_killer(ch, tch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_binding");
  } else if (get_ch_in_room(spirit)->peaceful)
    send_to_char("It's too peaceful here...\r\n", ch);
  else {
    act("$N suddenly becomes incapable of movement!", FALSE, spirit, 0, ch, TO_VICT);
    send_to_char("You suddenly notice you are stuck fast to the ground!\r\n", tch);
    AFF_FLAGS(tch).SetBit(AFF_BINDING);
    tch->points.binding = GET_LEVEL(spirit) * 2;
    spiritdata->services--;
  }
}

POWER(spirit_conceal)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_conceal!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  bool ignoring = FALSE;
  struct char_data *tch = get_char_room_vis(spirit, arg);
  if (affected_by_power(spirit, CONCEAL)) {
    act("$N stops providing that service.", FALSE, ch, 0, spirit, TO_CHAR);
    stop_spirit_power(spirit, CONCEAL);
    return;
  }
  if (!tch)
    send_to_char("Use conceal against which target?\r\n", ch);
  else if (tch == spirit || affected_by_power(tch, CONCEAL))
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || would_become_killer(ch, tch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_conceal");
  } else {
    act("$n vanishes from sight.", FALSE, spirit, 0, ch, TO_VICT);
    send_to_char("The terrain seems to cover your tracks.\r\n", tch);
    make_spirit_power(spirit, tch, CONCEAL);
    spiritdata->services--;
  }
}

POWER(spirit_confusion)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_confusion!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  struct char_data *tch = get_char_room_vis(spirit, arg);
  if (affected_by_power(spirit, CONFUSION)) {
    act("$N stops providing that service.", FALSE, ch, 0, spirit, TO_CHAR);
    stop_spirit_power(spirit, CONFUSION);
    return;
  }

  FAILURE_CASE(GET_LEVEL(spirit) < 3, "Only spirits of force 3 and higher can use this power.");
  FAILURE_CASE(!tch, "Use confusion against which target?");
  FAILURE_CASE(tch == spirit, "It refuses to harm itself.");
  FAILURE_CASE(tch == ch, "It refuses to harm you.");
  FAILURE_CASE(affected_by_power(tch, CONFUSION), "They're already affected by that power.");
  FAILURE_CASE(get_ch_in_room(spirit)->peaceful, "It's too peaceful here...");
  FAILURE_CASE(!can_hurt(ch, tch, TYPE_HIT, TRUE) || would_become_killer(ch, tch), "You can't harm them.");
  FAILURE_CASE(MOB_FLAGGED(tch, MOB_INANIMATE), "Confusion doesn't work on machines.");

  if (IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_confusion");
    return;
  }

  act("You murmur and gesture towards $N, who winces and clutches at $S head.", FALSE, ch, 0, tch, TO_CHAR);
  act("$n murmurs something and gestures towards you. Almost immediately, the world shifts and warps unnaturally around you.", FALSE, ch, 0, tch, TO_VICT);
  act("$n murmurs something and gestures towards $N, who winces and clutches at $S head.", FALSE, ch, 0, tch, TO_NOTVICT);

  make_spirit_power(spirit, tch, CONFUSION);
  spiritdata->services--;

  if (CAN_SEE(tch, ch)) {
    set_fighting(tch, ch);
    set_fighting(ch, tch);
  }

  WAIT_STATE(ch, 2 RL_SEC);
}

POWER(spirit_engulf)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_engulf!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  bool ignoring = FALSE;
  struct char_data *tch = get_char_room_vis(spirit, arg);
  if (affected_by_power(spirit, ENGULF)) {
    act("$N stops providing that service.", FALSE, ch, 0, spirit, TO_CHAR);
    stop_spirit_power(spirit, ENGULF);
    return;
  }
  if (!tch)
    send_to_char("Use movement against which target?\r\n", ch);
  else if (tch == spirit || tch == ch || affected_by_power(tch, ENGULF))
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (get_ch_in_room(spirit)->peaceful)
    send_to_char("It's too peaceful here...\r\n", ch);
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || would_become_killer(ch, tch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_engulf");
  }
  else {
    act("$n rushes towards $N and attempts to engulf them!", FALSE, spirit, 0, tch, TO_ROOM);
    int target = GET_QUI(spirit), targskill = get_skill(tch, SKILL_UNARMED_COMBAT, target);
    int success = success_test(GET_QUI(spirit), targskill) - success_test(targskill, GET_QUI(spirit));
    if (success < 1) {
      act("$n successfully dodges the attack!", TRUE, tch, 0, 0, TO_ROOM);
      send_to_char("You successfully dodge!\r\n", tch);
      return;
    }
    if (IS_SPIRIT(spirit) || (IS_PC_CONJURED_ELEMENTAL(spirit) && GET_SPARE1(spirit) == ELEM_WATER)) {
      act("The water in the air surrounding $n seems to quickly condense and engulf $s!", FALSE, tch, 0, 0, TO_ROOM);
      send_to_char("The water in the air around you seems to condense and swallow you up!\r\n", tch);
    } else {
      switch (GET_SPARE1(spirit)) {
      case ELEM_FIRE:
        act("A strange, unnatural fire suddenly engulfs $n!", FALSE, tch, 0, 0, TO_ROOM);
        send_to_char("Fire suddenly engulfs your entire body!\r\n", tch);
        break;
      case ELEM_EARTH:
        act("The ground seems to rise up from below and encase $n!", FALSE, tch, 0, 0, TO_ROOM);
        send_to_char("Clods of mud and earth slam into you, forming a suffocating coccoon!\r\n", tch);
        break;
      case ELEM_AIR:
        act("$n suddenly falls to $s knees and begins to retch!", FALSE, tch, 0, 0, TO_ROOM);
        send_to_char("A huge pressure falls on your lungs and you find it impossible to breathe!\r\n", tch);
        break;
      }
    }
    make_spirit_power(spirit, tch, ENGULF);
    set_fighting(spirit, tch);
    set_fighting(tch, spirit);
    GET_EXTRA(tch) = 0;
    spiritdata->services--;
  }
}

POWER(spirit_fear)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_fear!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  bool ignoring = FALSE;
  struct char_data *tch = get_char_room_vis(spirit, arg);
  if (!tch)
    send_to_char("Use fear against which target?\r\n", ch);
  else if (tch == ch)
    send_to_char("You cannot target yourself with that power.\r\n", ch);
  else if (tch == spirit)
    send_to_char(ch, "The %s refuses to harm itself.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (get_ch_in_room(spirit)->peaceful)
    send_to_char("It's too peaceful here...\r\n", ch);
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || would_become_killer(ch, tch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_fear");
  }
  else {
    int success = success_test(GET_SPARE2(spirit), GET_WIL(tch)) - success_test(GET_WIL(tch), GET_SPARE2(spirit));
    if (success < 1) {
      send_to_char("A dark shadow passes over your mind, but is quickly gone.\r\n", tch);
      snprintf(buf, sizeof(buf), "%s fails to instill fear in $N.", CAP(GET_NAME(spirit)));
      act(buf, FALSE, ch, 0, tch, TO_CHAR);
    } else {
      AFF_FLAGS(tch).SetBit(AFF_FEAR);
      send_to_char("An all consuming terror overcomes you!\r\n", tch);
      snprintf(buf, sizeof(buf), "%s succeeds in instilling fear in $N.", CAP(GET_NAME(spirit)));
      act(buf, FALSE, ch, 0, tch, TO_CHAR);
      extern ACMD_CONST(do_flee);
      do_flee(tch, "", 0, 0);
    }
    spiritdata->services--;
  }
}

POWER(spirit_flameaura)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_flameaura!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  if (!MOB_FLAGGED(spirit, MOB_FLAMEAURA))
    act("$n's body erupts in flames.", FALSE, spirit, 0, 0, TO_ROOM);
  else
    act("The flames surrounding $n subsides.", FALSE, spirit, 0, 0, TO_ROOM);
  MOB_FLAGS(spirit).ToggleBit(MOB_FLAMEAURA);
  spiritdata->services--;
}

POWER(spirit_flamethrower)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_flamethrower!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  bool ignoring = FALSE;
  struct char_data *tch = get_char_room_vis(spirit, arg);
  if (!tch)
    send_to_char("Use flamethrower against which target?\r\n", ch);
  else if (tch == ch)
    send_to_char("You cannot target yourself with that power.\r\n", ch);
  else if (tch == spirit)
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (get_ch_in_room(spirit)->peaceful)
    send_to_char("It's too peaceful here...\r\n", ch);
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || would_become_killer(ch, tch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_flamethrower");
  }
  else {
    snprintf(buf, sizeof(buf), "moderate %s", arg);
    cast_spell(spirit, SPELL_FLAMETHROWER, 0, GET_LEVEL(spirit), buf);
  }
}

POWER(spirit_guard)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_guard!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  if (!MOB_FLAGGED(spirit, MOB_SPIRITGUARD))
    act("$n begins to guard the area from accidents.", FALSE, spirit, 0, ch, TO_VICT);
  else
    act("$n stops guarding the area from accidents.", FALSE, spirit, 0, ch, TO_VICT);
  MOB_FLAGS(spirit).ToggleBit(MOB_SPIRITGUARD);
  spiritdata->services--;
}

POWER(spirit_leave)
{
  if (spirit) {
    act("$n vanishes back into the metaplanes.", TRUE, spirit, 0, ch, TO_NOTVICT);
    send_to_char(ch, "%s returns to the metaplanes to await further orders.\r\n", CAP(GET_NAME(spirit)));
    extract_char(spirit);
  } else {
    mudlog("SYSERR: Received NULL spirit to spirit_leave!", ch, LOG_SYSLOG, TRUE);
  }
  spiritdata->called = FALSE;
}

POWER(spirit_dematerialize)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_dematerialize!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  act("$n fades from the physical realm.\r\n", TRUE, spirit, 0, ch, TO_ROOM);
  MOB_FLAGS(spirit).RemoveBits(MOB_DUAL_NATURE, MOB_FLAMEAURA, ENDBIT);
  MOB_FLAGS(spirit).SetBit(MOB_ASTRAL);
  // spiritdata->services--;
}

POWER(spirit_materialize)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_materialize!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  if (IS_DUAL(spirit)) {
    send_to_char(ch, "%s is already materialized.\r\n", CAP(GET_NAME(spirit)));
    return;
  }
  MOB_FLAGS(spirit).SetBit(MOB_DUAL_NATURE);
  MOB_FLAGS(spirit).RemoveBit(MOB_ASTRAL);
  // spiritdata->services--;
  act("$n takes on a physical form.", TRUE, spirit, 0, ch, TO_ROOM);
}

POWER(spirit_movement)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_movement!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  bool ignoring = FALSE;
  int increase = 0;
  if (affected_by_power(spirit, MOVEMENTUP)) {
    act("$N stops providing that service.", FALSE, ch, 0, spirit, TO_CHAR);
    stop_spirit_power(spirit, MOVEMENTUP);
    return;
  }
  if (affected_by_power(spirit, MOVEMENTDOWN)) {
    act("$N stops providing that service.", FALSE, ch, 0, spirit, TO_CHAR);
    stop_spirit_power(spirit, MOVEMENTDOWN);
    return;
  }
  if (get_ch_in_room(spirit)->peaceful) {
    send_to_char("It's too peaceful here...\r\n", ch);
    return;
  }
  two_arguments(arg, buf, buf1);
  if (!(*buf1 || *buf)) {
    send_to_char("Do you want to increase or decrease the movement of the target?\r\n", ch);
    return;
  }
  if (is_abbrev(buf1, "increase"))
    increase = 1;
  else if (is_abbrev(buf1, "decrease"))
    increase = -1;
  if (!increase) {
    send_to_char("You must specify increase or decrease.\r\n", ch);
    return;
  }
  struct char_data *tch = get_char_room_vis(spirit, buf);
  if (!tch)
    send_to_char("Use movement against which target?\r\n", ch);
  else if (tch == spirit || affected_by_power(tch, increase > 0 ? MOVEMENTUP : MOVEMENTDOWN))
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || (increase < 0 && would_become_killer(ch, tch))) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_movement");
  }
  else {
    act("$n performs that service for you.", FALSE, spirit, 0, ch, TO_VICT);
    if (increase > 0)
      send_to_char("You feel something pushing you forward faster.\r\n", tch);
    else
      send_to_char("You face heavy resistance as you try and move forward.\r\n", tch);
    make_spirit_power(spirit, tch, increase > 0 ? MOVEMENTUP : MOVEMENTDOWN);
    spiritdata->services--;
  }
}

POWER(spirit_breath)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_breath!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  bool ignoring = FALSE;
  struct char_data *tch = get_char_room_vis(spirit, arg);
  if (!tch)
    send_to_char("Use noxious breath against which target?\r\n", ch);
  else if (tch == ch)
    send_to_char("You cannot target yourself with that power.\r\n", ch);
  else if (tch == spirit)
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (get_ch_in_room(spirit)->peaceful)
    send_to_char("It's too peaceful here...\r\n", ch);
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || would_become_killer(ch, tch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_breath");
  }
  else {
    act("$n turns towards $N as a cloud of noxious fumes forms around $S.", FALSE, spirit, 0, tch, TO_NOTVICT);
    act("$n lets forth a stream of noxious fumes in your direction.", FALSE, spirit, 0, tch, TO_VICT);
    spiritdata->services--;
    int dam = convert_damage(stage(-success_test(MAX(GET_WIL(tch), GET_BOD(tch)), GET_SPARE2(spirit)), SERIOUS));
    if (dam > 0) {
      act("$n chokes and coughs.", FALSE, tch, 0, 0, TO_ROOM);
      send_to_char("The noxious fumes fill your throat and lungs, causing your vision to swim.\r\n", tch);
      damage(spirit, tch, dam, TYPE_FUMES, MENTAL);
    } else {
      act("$n waves $s hand in front of $s face, dispersing the fumes.", FALSE, tch, 0, 0, TO_ROOM);
      send_to_char("You easily resist the noxious fumes.\r\n", tch);
    }
  }
}

POWER(spirit_attack)
{
  if (!spirit) {
    mudlog("SYSERR: Received NULL spirit to spirit_attack!", ch, LOG_SYSLOG, TRUE);
    send_to_char("Sorry, something went wrong. This spirit is likely unusable.\r\n", ch);
    return;
  }

  bool ignoring = FALSE;
  struct char_data *tch = get_char_room_vis(spirit, arg);
  if (!tch)
    send_to_char("Use attack which target?\r\n", ch);
  else if (tch == ch)
    send_to_char(ch, "Ordering your own %s to attack you is not a good idea.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (tch == spirit)
    send_to_char(ch, "The %s refuses to attack itself.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
  else if (get_ch_in_room(spirit)->peaceful)
    send_to_char("It's too peaceful here...\r\n", ch);
  else if (!can_hurt(ch, tch, TYPE_HIT, TRUE) || (ignoring = IS_IGNORING(tch, is_blocking_ic_interaction_from, ch)) || would_become_killer(ch, tch)) {
    send_to_char(ch, "The %s refuses to perform that service.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    if (ignoring)
      log_attempt_to_bypass_ic_ignore(ch, tch, "spirit_attack");
  }
  else {
    if (would_become_killer(ch, tch)) {
      send_to_char("That would make you a PLAYER KILLER! Both you and your opponent must `toggle PK` to do that.\r\n", ch);
      return;
    }

    set_fighting(spirit, tch);
    if (!FIGHTING(tch) && CAN_SEE(tch, spirit))
      set_fighting(tch, spirit);
    spiritdata->services--;
  }
}

POWER(spirit_psychokinesis)
{}

POWER(spirit_search)
{}

struct order_data services[] =
  {
    {"Appear", spirit_appear, 0
    },
    {"Sorcery", spirit_sorcery, 0},
    {"Study", spirit_study, 0},
    {"Sustain", spirit_sustain, 0},
    {"Accident", spirit_accident, 1}, // hostile
    {"Binding", spirit_binding, 1},  // hostile?
    {"Concealment", spirit_conceal, 1},
    {"Confusion", spirit_confusion, 0}, // hostile?
    {"Dematerialize", spirit_dematerialize, 1},
    {"Engulf", spirit_engulf, 1}, // hostile
    {"Fear", spirit_fear, 0}, // hostile
    {"Flame Aura", spirit_flameaura, 1}, // hostile
    {"Flamethrower", spirit_flamethrower, 1}, // hostile
    {"Guard", spirit_guard, 1},
    {"Leave", spirit_leave, 0},
    {"Materialize", spirit_materialize, 0},
    {"Movement", spirit_movement, 1},
    {"Breath", spirit_breath, 1}, // hostile
    {"Psychokinesis", spirit_psychokinesis, 1}, // hostile?
    {"Search", spirit_search, 1},
    {"Attack", spirit_attack, 1} // hostile
  };

ACMD(do_order)
{
  if (GET_ASPECT(ch) == ASPECT_SORCERER || GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE || !GET_SKILL(ch, SKILL_CONJURING)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  half_chop(argument, buf, buf1, sizeof(buf1));
  struct spirit_data *spirit;
  int i, order = 0;
  if (!(i = atoi(buf)) || i > GET_NUM_SPIRITS(ch)) {
    send_to_char(ch, "Which %s do you wish to give an order to?\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
    return;
  }

  // It's not worth parsing this whole thing out for changes. If they use the command, just consider their spirits dirty.
  GET_ELEMENTALS_DIRTY_BIT(ch) = TRUE;

  for (spirit = GET_SPIRIT(ch); spirit; spirit = spirit->next)
    if (--i == 0)
      break;
  if (!*buf1) {
    send_to_char("Available Services: \r\n", ch);
    if (GET_TRADITION(ch) == TRAD_HERMETIC) {
      if (!spirit->called)
        send_to_char("  ^WMaterialize^n\r\n", ch);
      else {
        send_to_char("  Aid ^WSorcery^n\r\n"
                     "  Aid ^WStudy^n\r\n"
                     "  ^WSustain^n Spell\r\n"
                     "  ^WMaterialize^n\r\n"
                     "  ^WDematerialize^n\r\n"
                     "  ^WLeave^n\r\n"
                     "  ^WEngulf^n\r\n", ch);
        switch(spirit->type) {
        case ELEM_FIRE:
          send_to_char("  ^WFlame Aura^n\r\n"
                       "  ^WFlamethrower^n\r\n", ch);
          break;
        case ELEM_WATER:
        case ELEM_EARTH:
          send_to_char("  ^WMovement^n\r\n", ch);
          break;
        case ELEM_AIR:
          send_to_char("  ^WMovement^n\r\n"
                       "  Noxious ^WBreath^n\r\n", ch);
                       /* "  ^WPsychokinesis^n\r\n" */
          break;
        }
      }
    } else {
      send_to_char("  ^WMaterialize^n\r\n"
                   "  ^WDematerialize^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_ACCIDENT, TRAD_SHAMANIC))
        send_to_char("  ^WAccident^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_BINDING, TRAD_SHAMANIC))
        send_to_char("  ^WBinding^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_CONCEAL, TRAD_SHAMANIC))
        send_to_char("  ^WConcealment^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_CONFUSION, TRAD_SHAMANIC))
        send_to_char("  ^WConfusion^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_ENGULF, TRAD_SHAMANIC))
        send_to_char("  ^WEngulf^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_FEAR, TRAD_SHAMANIC))
        send_to_char("  ^WFear^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_GUARD, TRAD_SHAMANIC))
        send_to_char("  ^WGuard^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_MOVEMENT, TRAD_SHAMANIC))
        send_to_char("  ^WMovement^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_BREATH, TRAD_SHAMANIC))
        send_to_char("  Noxious ^WBreath^n\r\n", ch);
      /* Not implemented yet. -LS
      if (spirit_can_perform(spirit->type, SERV_PSYCHOKINESIS, TRAD_SHAMANIC))
        send_to_char("  ^WPsychokinesis^n\r\n", ch);
      if (spirit_can_perform(spirit->type, SERV_SEARCH, TRAD_SHAMANIC))
        send_to_char("  ^WSearch^n\r\n", ch);
      */
    }
    send_to_char("  Attack\r\n", ch);
  } else {
    half_chop(buf1, buf, buf2, sizeof(buf2));
    for (;order < NUM_SERVICES; order++) {
      if (is_abbrev(buf, services[order].name) && spirit_can_perform(spirit->type, order, GET_TRADITION(ch)))
        break;
    }
    if (order == NUM_SERVICES) {
      send_to_char(ch, "Which service do you wish to order the %s to perform?\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
      return;
    }
    if (GET_TRADITION(ch) == TRAD_HERMETIC) {
      if (order == SERV_APPEAR) {
        if (spirit->called) {
          send_to_char(ch, "That %s is already here!\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
          return;
        } else {
          spirit_appear(ch, NULL, spirit, buf2);
          return;
        }
      } else if (!spirit->called) {
        spirit_appear(ch, NULL, spirit, buf2);
        // send_to_char(ch, "That %s is waiting on the metaplanes.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
        // return;
      }
    }
    struct char_data *mob = find_spirit_by_id(spirit->id, GET_IDNUM(ch));

    if (!mob) {
      if (order == SERV_LEAVE) {
        ((*services[order].func) (ch, mob, spirit, buf2));
        return;
      }

      send_to_char(ch, "That %s has been ensnared by forces you cannot control. Your only option is to release it.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
      snprintf(buf, sizeof(buf), "SYSERR: %s belonging to %s (%ld) has disappeared unexpectedly-- did someone purge it?", GET_TRADITION(ch) == TRAD_HERMETIC ? "Elemental" : "Spirit",
              GET_CHAR_NAME(ch), GET_IDNUM(ch));
      mudlog(buf, ch, LOG_SYSLOG, TRUE);
      return;
    }

    if (services[order].type == 1 && MOB_FLAGGED(mob, MOB_ASTRAL)) {
      send_to_char(ch, "That %s must materialize before it can use that power.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
      return;
    }
    if (spirit->services < 1 && order != SERV_LEAVE) {
      send_to_char(ch, "The %s no longer listens to you.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
      send_to_char(ch, "^[F222](OOC: You should RELEASE your %s since they don't owe you any more services.)^n\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");
      return;
    }
    ((*services[order].func) (ch, mob, spirit, buf2));

    // This also extracts nature spirits and thus immediately ends open ended powers such as conceal, confusion, etc.
    // Easier to just require the conjurer to manually release an elemental/spirit that has 0 services remaining.
    // if (order != SERV_LEAVE)
    //   elemental_fulfilled_services(ch, mob, spirit);
  }
}

void send_domains_to_char(struct char_data *ch) {
  struct room_data *temp_room = get_ch_in_room(ch);
  
  if (GET_DOMAIN(ch) == SPIRIT_SPECIAL_DOMAIN_SKY) {
    send_to_char("You are currently standing in the Sky domain, granting access to Mist, Storm, and Wind spirits.\r\n", ch);
  } else {
    send_to_char(ch, "You are currently standing in the %s domain.\r\n", spirits[GET_DOMAIN(ch)].name);
  }
  
  if (SECT(temp_room) != SPIRIT_FOREST && SECT(temp_room) != SPIRIT_HEARTH && !ROOM_FLAGGED(temp_room, ROOM_INDOORS)) {
    switch (SECT(temp_room)) {
      case SPIRIT_MIST:
      case SPIRIT_WIND:
      case SPIRIT_STORM:
        // There is no switch message: you're in the Sky domain already.
        break;
      default:
        send_to_char(ch, "You can switch %s the following domains here:\r\n  %s\r\n  Sky spirit\r\n", 
                      GET_DOMAIN(ch) != SECT(temp_room) && GET_DOMAIN(ch) != SPIRIT_SPECIAL_DOMAIN_SKY ? "to" : "between",
                      spirits[SECT(temp_room)].name);
    }
  }
}

ACMD(do_domain)
{
  if (GET_TRADITION(ch) != TRAD_SHAMANIC) {
    send_to_char("You have no sense of domain.\r\n", ch);
    return;
  }
  struct room_data *temp_room = get_ch_in_room(ch);
  if (!*argument) {
    send_domains_to_char(ch);
  } else {
    struct spirit_data *next;
    skip_spaces(&argument);
    int newdomain = -1;

    // Prevent switching to Sky if you can't currently do so.
    if (is_abbrev(argument, "sky spirit")
        || is_abbrev(argument, spirits[SPIRIT_MIST].name)
        || is_abbrev(argument, spirits[SPIRIT_STORM].name)
        || is_abbrev(argument, spirits[SPIRIT_WIND].name))
    {
      if (SECT(temp_room) == SPIRIT_FOREST || SECT(temp_room) == SPIRIT_HEARTH || ROOM_FLAGGED(temp_room, ROOM_INDOORS)) {
        send_to_char("You have no sense of the sky from in here.\r\n", ch);
        return;
      } else {
        newdomain = SPIRIT_SPECIAL_DOMAIN_SKY;
      }
    } else {
      if (is_abbrev(argument, spirits[SECT(temp_room)].name)) {
        newdomain = SECT(temp_room);
      } else {
        // See if they gave us a valid domain.
        for (int spirit_idx = 0; spirit_idx < NUM_SPIRITS; spirit_idx++) {
          if (spirit_idx == SPIRIT_MIST || spirit_idx == SPIRIT_STORM || spirit_idx == SPIRIT_WIND)
            continue;
          
          if (is_abbrev(argument, spirits[spirit_idx].name)) {
            send_to_char(ch, "Your current location is not connected to the %s domain.\r\n", spirits[spirit_idx].name);
            return;
          }
        }

        // They gave us an invalid domain. Bail out.
        send_to_char("Which domain do you wish to focus on?\r\n", ch);
        send_domains_to_char(ch);
        return;
      }
    }

    FAILURE_CASE_PRINTF(newdomain == GET_DOMAIN(ch), "You are already focusing on the %s domain.", newdomain == SPIRIT_SPECIAL_DOMAIN_SKY ? "Sky spirit" : spirits[newdomain].name);

    GET_DOMAIN(ch) = newdomain;
    send_to_char(ch, "You switch your focus to the %s domain.\r\n", GET_DOMAIN(ch) == SPIRIT_SPECIAL_DOMAIN_SKY ? "Sky spirit" : spirits[GET_DOMAIN(ch)].name);
    
    // Dismiss any mismatched spirits.
    for (struct spirit_data *spirit = GET_SPIRIT(ch); spirit; spirit = next) {
      next = spirit->next;
      if (GET_DOMAIN(ch) != spirit->type && 
          (GET_DOMAIN(ch) != SPIRIT_SPECIAL_DOMAIN_SKY || (spirit->type != SPIRIT_MIST 
                                                            && spirit->type != SPIRIT_STORM 
                                                            && spirit->type != SPIRIT_WIND)))
      {
        struct spirit_data *temp;
        struct char_data *tch = find_spirit_by_id(spirit->id, GET_IDNUM(ch));
        if (tch) {
          send_to_char(ch, "You release %s from the rest of its services.\r\n", GET_NAME(tch));
          act("$n returns to the metaplanes.", TRUE, tch, 0, ch, TO_NOTVICT);
          extract_char(tch);
        }
        REMOVE_FROM_LIST(spirit, GET_SPIRIT(ch), next);
        GET_NUM_SPIRITS(ch)--;
        delete spirit;
        GET_ELEMENTALS_DIRTY_BIT(ch) = TRUE;
      }
    }
  }
}

bool _purge_boost(struct char_data *ch, int attribute_index) {
  // Set it to 1 tick left, then call the tick-down function.
  BOOST(ch)[attribute_index][0] = MIN(BOOST(ch)[attribute_index][0], 1);
  return process_single_boost(ch, attribute_index);
}

bool deactivate_power(struct char_data *ch, int power)
{
  if (GET_POWER_ACT(ch, power) == 0)
    return FALSE;
  GET_POWER_ACT(ch, power) = 0;
  switch (power) {
    case ADEPT_PERCEPTION:
      PLR_FLAGS(ch).RemoveBit(PLR_PERCEIVE);
      send_to_char("You return to your physical senses.\r\n", ch);
      break;
    case ADEPT_LOW_LIGHT:
      remove_vision_bit(ch, VISION_LOWLIGHT, VISION_BIT_IS_ADEPT_POWER);
      break;
    case ADEPT_THERMO:
      remove_vision_bit(ch, VISION_THERMOGRAPHIC, VISION_BIT_IS_ADEPT_POWER);
      break;
    case ADEPT_FLARE:
      // Not actually a thing.
      // remove_vision_bit(ch, EYE_FLARECOMP, VISION_BIT_IS_ADEPT_POWER);
      break;
    case ADEPT_IMAGE_MAG:
      AFF_FLAGS(ch).RemoveBit(AFF_VISION_MAG_3);
      break;
    case ADEPT_LIVINGFOCUS:
      if (GET_SUSTAINED_NUM(ch))
        adept_release_spell(ch, FALSE);
      break;
    case ADEPT_BOOST_BOD:
      return _purge_boost(ch, BOD);
    case ADEPT_BOOST_QUI:
      return _purge_boost(ch, QUI);
    case ADEPT_BOOST_STR:
      return _purge_boost(ch, STR);
  }

  return FALSE;
}

ACMD(do_powerdown)
{
  FAILURE_CASE(GET_TRADITION(ch) != TRAD_ADEPT, "You don't have any adept powers to deactivate.");

  for (int i = 0; i < ADEPT_NUMPOWER; i++) {
    // This call returns TRUE if they die from it.
    if (deactivate_power(ch, i))
      return;
  }
  GET_POWER_POINTS(ch) = 0;
  affect_total(ch);
  send_to_char("You totally deactivate all your powers.\r\n", ch);
}

ACMD(do_deactivate)
{
  struct obj_data *obj;
  int i;

  if (GET_TRADITION(ch) == TRAD_ADEPT && !str_str(argument, "pain editor") && !str_str(argument, "editor") && !str_str(argument, "voice modulator")) {
    char name[120], tokens[MAX_STRING_LENGTH], *s;
    extern int ability_cost(int abil, int level);
    strncpy(tokens, argument, sizeof(tokens) - 1);
    if ((strtok(tokens, "\"") && (s = strtok(NULL, "\"")))
        || (strtok(tokens, "'") && (s = strtok(NULL, "'")))) {
      strncpy(name, s, sizeof(name) - 1);
      if ((s = strtok(NULL, "\0"))) {
        skip_spaces(&s);
        strncpy(buf1, s, sizeof(buf1) - 1);
      } else
        *buf1 = '\0';
      one_argument(argument, buf);
    } else {
      skip_spaces(&argument);
      strncpy(name, argument, sizeof(name) - 1);
    }

    // Find powers they have skill in first.
    for (i = 0; i < ADEPT_NUMPOWER; i++)
      if (GET_POWER_TOTAL(ch, i) && is_abbrev(name, adept_powers[i]))
        break;
    // Find powers they don't have skill in.
    if (i >= ADEPT_NUMPOWER)
      for (i = 0; i < ADEPT_NUMPOWER; i++)
        if (is_abbrev(name, adept_powers[i]))
          if (!GET_POWER_TOTAL(ch, i)) {
            send_to_char(ch, "You haven't learned the %s power yet.\r\n", adept_powers[i]);
            return;
          }

    if (i < ADEPT_NUMPOWER) {
      if (!GET_POWER_ACT(ch, i))
        send_to_char(ch, "You don't have %s activated.\r\n", adept_powers[i]);
      else {
        int total = 0;
        for (int q = GET_POWER_ACT(ch, i); q > 0; q--)
          total += ability_cost(i, q);
        GET_POWER_POINTS(ch) -= total;
        if (deactivate_power(ch, i))
          return;
        affect_total(ch);
        send_to_char(ch, "You completely deactivate your %s power.\r\n", adept_powers[i]);
      }
      return;
    }
  }
  skip_spaces(&argument);

  if (is_abbrev(argument, "pain editor") || is_abbrev(argument, "editor")) {
    for (obj = ch->bioware; obj; obj = obj->next_content)
      if (GET_OBJ_VAL(obj, 0) == BIO_PAINEDITOR) {
        if (!GET_OBJ_VAL(obj, 3))
          send_to_char("Your Pain Editor isn't activated.\r\n", ch);
        else {
          GET_OBJ_VAL(obj, 3) = 0;
          send_to_char("Your body starts to tingle as your perception of touch returns.\r\n", ch);
          update_pos(ch);
        }
        return;
      }
  }

  if (is_abbrev(argument, "voice modulator")) {
    for (obj = ch->cyberware; obj; obj = obj->next_content)
      if (GET_OBJ_VAL(obj, 0) == CYB_VOICEMOD) {
        if (!GET_OBJ_VAL(obj, 3))
          send_to_char("Your Voice Modulator isn't activated.\r\n", ch);
        else {
          GET_OBJ_VAL(obj, 3) = 0;
          send_to_char("Your voice is no longer being masked.\r\n", ch);
        }
        return;
      }
  }

  if (!(obj = get_object_in_equip_vis(ch, argument, ch->equipment, &i))
      && !(obj = get_obj_in_list_vis(ch, argument, ch->carrying))
      && !(obj = get_obj_in_list_vis(ch, argument, ch->cyberware)))
  {
    send_to_char("Which focus, power, or implant do you want to deactivate?\r\n", ch);
    return;
  }

  if (GET_OBJ_TYPE(obj) == ITEM_CYBERWARE) {
    switch (GET_CYBERWARE_TYPE(obj)) {
      case CYB_ARMS:
        if (IS_SET(GET_CYBERWARE_FLAGS(obj), ARMS_MOD_GYROMOUNT)) {
          if (!GET_CYBERWARE_IS_DISABLED(obj)) {
            send_to_char(ch, "You deactivate the gyromount on %s.\r\n", decapitalize_a_an(GET_OBJ_NAME(obj)));
          } else {
            send_to_char(ch, "%s's gyromount was already deactivated.\r\n", CAP(GET_OBJ_NAME(obj)));
          }
          GET_CYBERWARE_IS_DISABLED(obj) = TRUE;
          return;
        }
        send_to_char(ch, "%s doesn't have a gyromount to deactivate.\r\n", CAP(GET_OBJ_NAME(obj)));
        return;
    }
    send_to_char(ch, "You can't deactivate %s.\r\n", decapitalize_a_an(GET_OBJ_NAME(obj)));
    return;
  }

  if (GET_OBJ_TYPE(obj) == ITEM_FOCUS) {
    if (GET_FOCUS_ACTIVATED(obj) < 1)
      send_to_char(ch, "%s isn't activated.\r\n", GET_OBJ_NAME(obj));
    else {
      if (GET_FOCUS_TYPE(obj) == FOCI_SUSTAINED) {
        send_to_char(ch, "The only way to deactivate %s is to release the spell it's sustaining.\r\n", GET_OBJ_NAME(obj));
        return;
      }
      GET_OBJ_VAL(obj, 4) = 0;
      GET_FOCI(ch)--;
      affect_total(ch);
      send_to_char(ch, "You deactivate %s.\r\n", GET_OBJ_NAME(obj));
    }
  } else if (GET_OBJ_TYPE(obj) == ITEM_MONEY && GET_ITEM_MONEY_IS_CREDSTICK(obj) && GET_ITEM_MONEY_CREDSTICK_OWNER_ID(obj) == GET_IDNUM(ch)) {
    GET_ITEM_MONEY_CREDSTICK_IS_PC_OWNED(obj) = GET_ITEM_MONEY_CREDSTICK_OWNER_ID(obj) = GET_ITEM_MONEY_CREDSTICK_LOCKCODE(obj) = 0;
    send_to_char(ch, "You deactivate %s.\r\n", GET_OBJ_NAME(obj));
  } else send_to_char(ch, "You can't deactivate %s.\r\n", GET_OBJ_NAME(obj));
}

ACMD(do_destroy)
{
  struct obj_data *obj;

  // Message sent in function.
  if (ch_is_blocked_by_apartment_restrictions(ch))
    return;

  if (!*argument) {
    send_to_char("Destroy which lodge, circle, object, or ritual component set?\r\n", ch);
    return;
  }

  skip_spaces(&argument);

  if (ch->in_veh || !(obj = get_obj_in_list_vis(ch, argument, ch->in_room->contents))) {
    send_to_char(ch, "You don't see a lodge, circle, breakable object, or ritual component set named '%s' %s.\r\n", argument, ch->in_room ? "anywhere around you" : "in this vehicle");
    send_to_char(ch, "(Are you looking for the ##^WJUNK^n command?)\r\n");
    return;
  }

  if (GET_OBJ_TYPE(obj) == ITEM_MAGIC_TOOL && (GET_OBJ_VAL(obj, 0) == TYPE_LODGE || GET_OBJ_VAL(obj, 0) == TYPE_CIRCLE)) {
    if (GET_OBJ_VAL(obj, 0) == TYPE_LODGE) {
      send_to_char(ch, "You pull down the supports and pack away the talismans.\r\n");
      act("$n pulls down $p.", FALSE, ch, obj, 0, TO_ROOM);
    } else {
      send_to_char(ch, "You rub your feet along the lines making up the hermetic circle, erasing them.\r\n");
      act("$n uses $s feet to rub out $p.", FALSE, ch, obj, 0, TO_ROOM);
    }
  } else if (GET_OBJ_VNUM(obj) == OBJ_RITUAL_SPELL_COMPONENTS) {
    send_to_char(ch, "You gather up the wasted ritual components and trash them.\r\n");
    act("$n gathers up the ritual components and trashes them.", FALSE, ch, 0, 0, TO_ROOM);
  } else if (GET_OBJ_TYPE(obj) == ITEM_DESTROYABLE) {
    if (ch_is_blocked_by_quest_protections(ch, obj, TRUE, TRUE)) {
      send_to_char(ch, "%s isn't yours-- better leave it be.\r\n", GET_OBJ_NAME(obj));
      return;
    }

    send_to_char(ch, "You take a moment to wreck %s as thoroughly as you can.\r\n", GET_OBJ_NAME(obj));
    act("$n takes a moment to wreck $p as thoroughly as $e can.", FALSE, ch, obj, 0, TO_ROOM);
  } else {
    send_to_char(ch, "You can't destroy %s. Maybe pick it up and ##^WJUNK^n it?\r\n", GET_OBJ_NAME(obj));
    return;
  }

  // If we've gotten here, we've sent a message and are ready to destroy the item.
  // Check quest completion.
  if (COULD_BE_ON_QUEST(ch))
    check_quest_destroy(ch, obj);

  // Destroy it.
  extract_obj(obj);
}

ACMD(do_track)
{
  if (!IS_PROJECT(ch)) {
    if (!handle_player_docwagon_track(ch, argument)) {
      send_to_char(ch, "You have to be projecting to astrally track.%s\r\n",
                   AFF_FLAGGED(ch, AFF_WEARING_ACTIVE_DOCWAGON_RECEIVER) ? "  (If you're looking for a patient, use ^WDOCWAGON TRACK <name>^n to find them.)" : "");
    }
    return;
  }
  if (AFF_FLAGGED(ch->desc->original, AFF_TRACKING)) {
    AFF_FLAGS(ch->desc->original).RemoveBit(AFF_TRACKING);
    send_to_char("You stop searching the astral plane.\r\n", ch);
    return;
  }
  int success;
  skip_spaces(&argument);
  if (!*argument) {
    if (HUNTING(ch->desc->original)) {
      success = success_test(MAX(GET_INT(ch), GET_MAG(ch)/100), HOURS_SINCE_TRACK(ch->desc->original) + modify_target(ch));
      if (success > 0) {
        AFF_FLAGS(ch->desc->original).SetBit(AFF_TRACKING);
        send_to_char("You pick up the trail and continue tracking the astral signature.\r\n", ch);
      } else {
        HUNTING(ch->desc->original) = NULL;
        send_to_char("You seem to have lost the trail.\r\n", ch);
      }
    } else
      send_to_char("What do you wish to track the owner of?\r\n", ch);
    return;
  }
  struct char_data *vict;
  struct obj_data *obj;
  two_arguments(argument, buf, buf1);
  if (!generic_find(buf,  FIND_OBJ_INV | FIND_OBJ_ROOM | FIND_OBJ_EQUIP |
                    FIND_CHAR_ROOM, ch, &vict, &obj)) {
    send_to_char(ch, "You don't see anything named '%s' here.\r\n", buf);
    return;
  }
  if (vict) {
    if (*buf1) {
      obj = NULL;
      two_arguments(buf1, buf2, argument);
      int i = 0;
      if (!str_cmp(buf1, "spell")) {
        int spell = 0;
        if (*buf2)
          spell = atoi(buf2);
        for (struct sustain_data *sust = GET_SUSTAINED(vict); sust; sust = sust->next)
          if (!sust->is_caster_record && !spell--) {
            vict = sust->other;
            break;
          }
      } else if (!(obj = get_object_in_equip_vis(vict, buf1, vict->equipment, &i))) {
        send_to_char("They aren't wearing that.\r\n", ch);
        return;
      }
    } else if (IS_NPC(vict) && (GET_RACE(vict) == RACE_SPIRIT || GET_RACE(vict) == RACE_ELEMENTAL || GET_RACE(vict) == RACE_PC_CONJURED_ELEMENTAL) && GET_ACTIVE(vict)) {
      for (struct descriptor_data *desc = descriptor_list; desc; desc = desc->next)
        if (desc->original && GET_IDNUM(desc->original) == GET_ACTIVE(vict)) {
          vict = desc->original;
          break;
        } else if (desc->character && GET_IDNUM(desc->character) == GET_ACTIVE(vict)) {
          vict = desc->character;
          break;
        }
    } else {
      send_to_char("They are right here!\r\n", ch);
      return;
    }
  }
  if (obj) {
    vict = NULL;
    if (GET_OBJ_TYPE(obj) != ITEM_FOCUS
        && !(GET_OBJ_TYPE(obj) == ITEM_MAGIC_TOOL
        && (GET_OBJ_VAL(obj, 0) == TYPE_CIRCLE || GET_OBJ_VAL(obj, 0) == TYPE_LODGE))) {
      send_to_char(ch, "There is no astral signature present on %s.\r\n", GET_OBJ_NAME(obj));
      return;
    }
    int num = 3;
    if (GET_OBJ_TYPE(obj) == ITEM_FOCUS)
      num = 2;
    if (!GET_OBJ_VAL(obj, num)) {
      send_to_char(ch, "There is no astral signature present on %s.\r\n", GET_OBJ_NAME(obj));
      return;
    }
    for (struct descriptor_data *desc = descriptor_list; desc; desc = desc->next)
      if (desc->original && GET_IDNUM(desc->original) == GET_OBJ_VAL(obj, num)) {
        vict = desc->original;
        break;
      } else if (desc->character && GET_IDNUM(desc->character) == GET_OBJ_VAL(obj, num)) {
        vict = desc->character;
        break;
      }
  }
  success = success_test(GET_INT(ch), 4 + modify_target(ch));
  if (vict && success > 0) {
    if (get_ch_in_room(vict) == get_ch_in_room(ch)) {
      send_to_char("They're right here!\r\n", ch);
      return;
    }
    HUNTING(ch->desc->original) = vict;
    AFF_FLAGS(ch->desc->original).SetBit(AFF_TRACKING);
    HOURS_SINCE_TRACK(ch->desc->original) = 0;
    HOURS_LEFT_TRACK(ch->desc->original) = MAX(1, 4 / success);
    AFF_FLAGS(vict).SetBit(AFF_TRACKED);
    send_to_char("You begin to trace that astral signature back to its owner.\r\n", ch);
  } else {
    send_to_char("You can't seem to track them down.\r\n", ch);
    return;
  }
}

ACMD(do_manifest)
{
  if (!IS_PROJECT(ch)) {
    send_to_char("You can't manifest when you're not astrally projecting.\r\n", ch);
    return;
  }
  AFF_FLAGS(ch).ToggleBit(AFF_MANIFEST);
  if (AFF_FLAGGED(ch, AFF_MANIFEST)) {
    act("$n fades slowly into view.", TRUE, ch, 0, 0, TO_ROOM);
    send_to_char("You manifest your presence on the physical plane.\r\n", ch);
  } else {
    act("$n fades from the physical plane.", FALSE, ch, 0, 0, TO_ROOM);
    send_to_char("You vanish back into the astral plane.\r\n", ch);
  }
}

ACMD(do_dispell)
{
  if (GET_ASPECT(ch) == ASPECT_CONJURER || GET_TRADITION(ch) == TRAD_ADEPT || GET_TRADITION(ch) == TRAD_MUNDANE || !GET_SKILL(ch, SKILL_SORCERY)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  if (!*argument) {
    send_to_char("What spell do you wish to dispell?\r\n", ch);
    return;
  }
  skip_spaces(&argument);
  struct char_data *vict;
  two_arguments(argument, buf, buf2);
  if (!(vict = get_char_room_vis(ch, buf))) {
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", buf);
    return;
  }
  int x = atoi(buf2);
  if (x <= 0) {
    send_to_char("Dispell which spell?\r\n", ch);
    return;
  }
  struct sustain_data *sust = GET_SUSTAINED(vict);
  for (;sust; sust = sust->next)
    if (!sust->is_caster_record && !--x)
      break;
  if (!sust) {
    send_to_char("They don't have that many spells cast on them.\r\n", ch);
    return;
  }
  WAIT_STATE(ch, OFFENSIVE_SPELL_WAIT_STATE_TIME);
  int success = success_test(GET_SKILL(ch, SKILL_SORCERY) + MIN(GET_SKILL(ch, SKILL_SORCERY), GET_CASTING(ch)), sust->force + modify_target(ch));
  int type = sust->spell, force = sust->force;
  snprintf(buf, sizeof(buf), "Dispell $N's %s (force %d) using skill %d vs TN %d: %d successes.",
          spells[sust->spell].name,
          sust->force,
          GET_SKILL(ch, SKILL_SORCERY) + MIN(GET_SKILL(ch, SKILL_SORCERY), GET_CASTING(ch)),
          sust->force,
          success);
  act(buf, 0, ch, 0, vict, TO_ROLLS);
  if (success > 0) {
    spell_modify(vict, sust, FALSE);

    int prior_succ = sust->success;

    sust->success = MAX(((int) sust->success) - success, 0); // Since it's unsigned, we have to do shit like this.
    snprintf(buf, sizeof(buf), "Remaining successes on spell: %d.", sust->success);
    act(buf, 0, ch, 0, vict, TO_ROLLS);
    if (sust->success < 1) {
      send_to_char("You succeed in completely dispelling that spell.\r\n", ch);

      // Restore the prior successes so that spell_modify removes the correct amount from the target.
      sust->success = prior_succ;
      spell_modify(vict, sust, TRUE);
      end_sustained_spell(vict, sust);
    } else {
      spell_modify(vict, sust, TRUE);
      send_to_char("You succeed in weakening that spell.\r\n", ch);
    }
  } else
    send_to_char("You fail to weaken that spell.\r\n", ch);
  spell_drain(ch, type, force, 0);
}

ACMD(do_heal)
{
  if (GET_TRADITION(ch) != TRAD_ADEPT || !GET_POWER(ch, ADEPT_EMPATHICHEAL)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  struct char_data *vict;
  skip_spaces(&argument);
  if (!*argument) {
    send_to_char("Who do you wish to heal?\r\n", ch);
    return;
  }
  two_arguments(argument, arg, buf);
  if (!*buf)
    send_to_char("What damage level do you wish to heal them at?\r\n", ch);
  else if (GET_POS(ch) == POS_FIGHTING)
    send_to_char(TOOBUSY, ch);
  else if (!(vict = get_char_room_vis(ch, arg)))
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", arg);
  else if (GET_PHYSICAL(ch) <= 100)
    send_to_char("Succeeding in that task would surely kill you.\r\n", ch);
  else if (GET_PHYSICAL(vict) == GET_MAX_PHYSICAL(vict))
    send_to_char("They don't need your help.\r\n", ch);
  else if (GET_POS(vict) > POS_LYING)
    send_to_char("They have to be lying down to receive your help.\r\n", ch);
  else {
    int basedamage = 0;
    for (; *wound_name[basedamage] != '\n'; basedamage++)
      if (is_abbrev(buf, wound_name[basedamage]))
        break;
    if (basedamage > DEADLY || basedamage == 0) {
      send_to_char(ch, "'%s' is not a valid damage level, please choose between Light, Moderate, Serious and Deadly.\r\n", capitalize(buf));
      return;
    }

    WAIT_STATE(ch, 3 RL_SEC);

    int success = success_test(GET_MAG(ch) / 100, 10 - (GET_ESS(vict) / 100) + modify_target(ch));
    if (success < 1) {
      send_to_char("You fail to channel your energy into that pursuit.\r\n", ch);
      return;
    }
    success = MIN(damage_array[basedamage], MIN((GET_PHYSICAL(ch) / 100) - 1, success)) * 100;
    success = MIN(GET_MAX_PHYSICAL(vict) - GET_PHYSICAL(vict), success);
    GET_PHYSICAL(vict) += success;
    GET_PHYSICAL(ch) -= success;
    act("You feel $n place $s hands on you, $s minstration seems to cause your wounds to fade!", FALSE, ch, 0, vict, TO_VICT);
    act("You place your hands on $N, you feel $S pain and suffering transferred to your body!", FALSE, ch, 0, vict, TO_CHAR);
    act("$n places $s hands on $N, seemingly transferring the wound to $mself!", FALSE, ch, 0, vict, TO_NOTVICT);
    update_pos(vict);
    update_pos(ch);
  }
}

ACMD(do_relieve)
{
  if (GET_TRADITION(ch) != TRAD_ADEPT || !GET_POWER(ch, ADEPT_PAINRELIEF)) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  struct char_data *vict;
  skip_spaces(&argument);
  if (!*argument) {
    send_to_char("Who do you wish to heal?\r\n", ch);
    return;
  }
  if (GET_POS(ch) == POS_FIGHTING)
    send_to_char(TOOBUSY, ch);
  else if (!(vict = get_char_room_vis(ch, argument)))
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", argument);
  else if (GET_MENTAL(vict) == GET_MAX_MENTAL(vict))
    send_to_char("They don't need your help.\r\n", ch);
  else if (GET_POS(vict) > POS_LYING)
    send_to_char("They have to be lying down to receive your help.\r\n", ch);
  else {
    int success = success_test(GET_MAG(ch) / 100, 10 - (GET_ESS(vict) / 100) + modify_target(ch));
    if (success < 1) {
      send_to_char("You fail to channel your energy into that pursuit.\r\n", ch);
      return;
    }
    if (GET_MENTAL(vict) <= 0)
      GET_MENTAL(vict) = (int)(GET_MAX_MENTAL(vict) * 0.4);
    else if (GET_MENTAL(vict) <= GET_MAX_MENTAL(vict) * 0.4)
      GET_MENTAL(vict) = (int)(GET_MAX_MENTAL(vict) * 0.7);
    else if (GET_MENTAL(vict) <= GET_MAX_MENTAL(vict) * 0.7)
      GET_MENTAL(vict) = (int)(GET_MAX_MENTAL(vict) * 0.9);
    else
      GET_MENTAL(vict) = GET_MAX_MENTAL(vict);
    act("You feel $n place $s hands on you, a tingling feeling fills your body as your pain begins to subside", FALSE, ch, 0, vict, TO_VICT);
    act("Your hands warm slightly at the energy being channeled through them into $N's chakra points.", FALSE, ch, 0, vict, TO_CHAR);
    act("$n places $s hands on $N. $N appears to feel better.", FALSE, ch, 0, vict, TO_NOTVICT);
    WAIT_STATE(ch, 5 RL_SEC);
  }
}


ACMD(do_nervestrike)
{
  if (GET_TRADITION(ch) != TRAD_ADEPT) {
    send_to_char("You don't have the ability to do that.\r\n", ch);
    return;
  }
  if (!GET_POWER(ch, ADEPT_NERVE_STRIKE)) {
    send_to_char("You'll have to activate the Nerve Strike power first.\r\n", ch);
    return;
  }
  if (DEPRECATED_IS_NERVE(ch)) {
    DEPRECATED_IS_NERVE(ch) = FALSE;
    send_to_char("You will no longer use nerve strike.\r\n", ch);
  } else {
    DEPRECATED_IS_NERVE(ch) = TRUE;
    send_to_char("You will now use nerve strike.\r\n", ch);
  }
}
#define CH d->character

void disp_init_menu(struct descriptor_data *d)
{
  CLS(CH);
  send_to_char("1) Increase magic and learn metamagic technique\r\n"
               "2) Increase magic and change astral signature (^yno coded effect!^n)\r\n"
               "3) Shed a geas\r\n"
               "4) Return to game\r\n"
               "Enter initiation option: ", CH);
  d->edit_mode = INIT_MAIN;
}

bool can_select_metamagic(struct char_data *ch, int i)
{
  if (GET_TRADITION(ch) == TRAD_ADEPT) {
    switch (i) {
      case META_CENTERING:
        // Centering can go up an arbitrary number of levels.
        return GET_METAMAGIC(ch, i) % 2 == 0;
      case META_MASKING:
        return GET_METAMAGIC(ch, i) == 0;
      case META_DIVINING:
        return GET_METAMAGIC(ch, i) == 0;
      default:
        return FALSE;
    }
  }
  // All other metamagics can only be unlocked from 0.
  if (GET_METAMAGIC(ch, i))
    return FALSE;
  if (GET_ASPECT(ch) == ASPECT_CONJURER && (i == META_QUICKENING || i == META_REFLECTING || i == META_ANCHORING || i == META_SHIELDING))
    return FALSE;
  if (GET_ASPECT(ch) == ASPECT_SORCERER && i == META_INVOKING)
    return FALSE;
  return TRUE;
}

void disp_geas_menu(struct descriptor_data *d)
{
  CLS(CH);
  int x = 0;
  struct obj_data *obj = NULL;
  for (int i = 0; i < NUM_WEARS; i++) {
    if (!(obj = GET_EQ(CH, i)))
      continue;

    if (GET_OBJ_TYPE(obj) == ITEM_FOCUS && GET_FOCUS_GEAS(obj) == GET_IDNUM(CH)) {
      send_to_char(CH, "%d) %s\r\n", x++, GET_OBJ_NAME(obj));
    }
    else if ((i == WEAR_WIELD || i == WEAR_HOLD) && GET_OBJ_TYPE(obj) == ITEM_WEAPON
             && WEAPON_IS_FOCUS(obj) && GET_WEAPON_FOCUS_GEAS(obj) == GET_IDNUM(CH)) {
      send_to_char(CH, "%d) %s\r\n", x++, GET_OBJ_NAME(obj));
    }
  }
  send_to_char("q) Quit Initiation\r\nSelect geas to shed: ", CH);
  d->edit_mode = INIT_GEAS;
}

void disp_meta_menu(struct descriptor_data *d)
{
  CLS(CH);
  for (int i = 1; i < META_MAX; i++) {
    if (PRF_FLAGGED(CH, PRF_SCREENREADER)) {
      send_to_char(CH, "%d) %s%s^n\r\n", i, metamagic[i], can_select_metamagic(CH, i) ? " (can learn)" : " (cannot learn)");
    } else {
      send_to_char(CH, "%d) %s%s^n\r\n", i, can_select_metamagic(CH, i) ? "" : "^r", metamagic[i]);
    }
  }

  send_to_char("q) Quit Initiation\r\nSelect ability to learn: ", CH);
  d->edit_mode = INIT_META;
}

long calculate_init_nuyen_cost(int desired_grade) {
  if (desired_grade >= 6)
    return 825000;
  else
    return 25000 + (25000 * (1 << (desired_grade - 1)));
}

bool init_cost(struct char_data *ch, bool spend)
{
  int desired_grade = GET_GRADE(ch) + 1;
  long karmacost = (desired_grade + 5) * 300;
  long nuyencost = calculate_init_nuyen_cost(desired_grade);

  if (karmacost < 0) {
    send_to_char("Congratulations, you've hit the ceiling! You can't initiate until the code is fixed to allow someone at your rank to do so.\r\n", ch);
    mudlog_vfprintf(ch, LOG_SYSLOG, "lol init capped at %d for %s, karma overflowed... this game was not designed for that init level", GET_GRADE(ch), GET_CHAR_NAME(ch));
    return FALSE;
  }

  long tke = 0;
  if (karmacost > GET_KARMA(ch) || (GET_KARMA(ch) - karmacost) > GET_KARMA(ch)) {
    send_to_char(ch, "You do not have enough karma to initiate. It will cost you %.2f karma.\r\n", ((float) karmacost / 100));
    return FALSE;
  }
  if (nuyencost > GET_NUYEN(ch) || (GET_NUYEN(ch) - nuyencost) > GET_NUYEN(ch)) {
    send_to_char(ch, "You do not have enough nuyen to initiate. It will cost you %ld nuyen.\r\n", nuyencost);
    return FALSE;
  }

  switch (desired_grade) {
    case 1:
      tke = 0;
      break;
    case 2:
      tke = 100;
      break;
    case 3:
      tke = 200;
      break;
    default:
      tke = 200 + ((GET_GRADE(ch)-2)*200);
      break;
  }
  if (tke > GET_TKE(ch)) {
    send_to_char(ch, "You do not have high enough TKE to initiate. You need %ld TKE.\r\n", tke);
    return FALSE;
  }
  if (spend) {
    lose_nuyen(ch, nuyencost, NUYEN_OUTFLOW_INITIATION);
    GET_KARMA(ch) -= karmacost;
  }
  return TRUE;
}

ACMD(do_subpoint)
{
  struct char_data *vict;
  skip_spaces(&argument);
  if (!(vict = get_char_vis(ch, argument)))
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", argument);
  else if (GET_TRADITION(vict) != TRAD_ADEPT)
    send_to_char("You can only use this command on Adepts.\r\n", ch);
  else if (GET_PP(vict) <= 0)
    send_to_char("They do not have any power points remaining.\r\n", ch);
  else {
    send_to_char(ch, "You remove a power point from %s.\r\n", GET_CHAR_NAME(vict));
    GET_PP(vict) -= 100;
  }
}

ACMD(do_initiate)
{
  FAILURE_CASE(GET_TRADITION(ch) == TRAD_MUNDANE, "Sorry, initiations are for magic-using characters only.");

  skip_spaces(&argument);

  if (subcmd == SCMD_INITIATE && init_cost(ch, FALSE)) {
    // Enforce grade restrictions. We can't do this init_cost since it's used elsewhere.
    if ((GET_GRADE(ch) + 1) > INITIATION_CAP) {
      send_to_char("Congratulations, you've reached the initiation cap! You're not able to advance further.\r\n", ch);
      return;
    }

    // Check to see that they can afford it. This sends its own message.
    if (!init_cost(ch, FALSE)) {
      return;
    }
    STATE(ch->desc) = CON_INITIATE;
    PLR_FLAGS(ch).SetBit(PLR_INITIATE);
    disp_init_menu(ch->desc);
    return;
  }

  if (subcmd == SCMD_POWERPOINT) {
    FAILURE_CASE(GET_TRADITION(ch) != TRAD_ADEPT, "Sorry, only adepts can add powerpoints.");

    FAILURE_CASE(GET_KARMA(ch) < 2000, "You do not have enough karma to purchase a powerpoint. It costs 20 karma.\r\n");

    if (ch->points.extrapp > (int)(GET_TKE(ch) / 50)) {
      send_to_char(ch, "You haven't earned enough TKE to purchase %s powerpoint yet. You need at least %d.\r\n", ch->points.extrapp ? "another" : "a", 50 * ch->points.extrapp);
      return;
    }

    FAILURE_CASE(!*argument || str_cmp(argument, "confirm") != 0, "If you're sure you want to spend 20 karma to purchase a powerpoint, type ^WADDPOINT CONFIRM^n.\r\n");

    GET_KARMA(ch) -= 2000;
    GET_PP(ch) += 100;
    ch->points.extrapp++;
    send_to_char(ch, "You have purchased an additional powerpoint.\r\n");
    return;
  }
}
void init_parse(struct descriptor_data *d, char *arg)
{
  struct obj_data *obj = NULL;
  int number, i;
  switch (d->edit_mode)
  {
    case INIT_CONFIRM_SIGNATURE:
      if (*arg == 'y') {
        STATE(d) = CON_PLAYING;
        init_cost(CH, TRUE);
        GET_SIG(CH)++;
        GET_GRADE(CH)++;
        GET_SETTABLE_REAL_MAG(CH) += 100;
        if (GET_TRADITION(CH) == TRAD_ADEPT)
          GET_PP(CH) += 100;
        send_to_char("You feel your astral reflection shift and mold itself closer to the astral plane.\r\n", CH);
        STATE(d) = CON_PLAYING;
        PLR_FLAGS(CH).RemoveBit(PLR_INITIATE);
      } else {
        disp_init_menu(d);
      }
      break;
    case INIT_MAIN:
      switch (*arg)
      {
        case '1':
          disp_meta_menu(d);
          break;
        case '2':
          send_to_char("Are you sure? Beyond increasing your magic per usual, this will have no coded effect. Type 'y' to continue, anything else to abort.\r\n", CH);
          d->edit_mode = INIT_CONFIRM_SIGNATURE;
          break;
        case '3':
          disp_geas_menu(d);
          break;
        case '4':
          STATE(d) = CON_PLAYING;
          PLR_FLAGS(CH).RemoveBit(PLR_INITIATE);
          send_to_char("Initiation cancelled.\r\n", CH);
          break;
        default:
          disp_init_menu(d);
          break;
      }
      break;
    case INIT_GEAS:
      number = atoi(arg);
      if (*arg == 'q') {
        STATE(d) = CON_PLAYING;
        send_to_char("Initiation cancelled.\r\n", CH);
      } else if (number < 0) {
        send_to_char("Invalid Response. Select geas to shed: ", CH);
      } else {
        struct obj_data *focus_geas = NULL;
        for (i = 0; i < NUM_WEARS && (number >= 0); i++) {
          if (!(obj = GET_EQ(CH, i)))
            continue;

          if (GET_OBJ_TYPE(obj) == ITEM_FOCUS && GET_FOCUS_GEAS(obj) == GET_IDNUM(CH) && --number < 0) {
            focus_geas = obj;
          }
          else if ((i == WEAR_WIELD || i == WEAR_HOLD) && GET_OBJ_TYPE(obj) == ITEM_WEAPON
                   && WEAPON_IS_FOCUS(obj) && GET_WEAPON_FOCUS_GEAS(obj) == GET_IDNUM(CH) && --number < 0) {
            focus_geas = obj;
          }
        }

        if (!focus_geas) {
          send_to_char("You don't have that many geasa. Select geas to shed: ", CH);
          return;
        }
        init_cost(CH, TRUE);
        GET_GRADE(CH)++;
        GET_SETTABLE_REAL_MAG(CH) += 100;
        GET_FOCUS_GEAS(focus_geas) = 0;
        if (GET_TRADITION(CH) == TRAD_ADEPT)
          GET_PP(CH) += 100;
        send_to_char(CH, "You feel your magic return from that object, once again binding to your spirit.\r\n", CH);
        STATE(d) = CON_PLAYING;
        PLR_FLAGS(CH).RemoveBit(PLR_INITIATE);
      }
      break;
    case INIT_META:
      number = atoi(arg);
      if (!number) {
        STATE(d) = CON_PLAYING;
        send_to_char("Initiation cancelled.\r\n", CH);
      } else if (number >= META_MAX) {
        send_to_char("Invalid Response. Select another metamagic to unlock: ", CH);
      } else if (GET_METAMAGIC(CH, number) >= METAMAGIC_STAGE_UNLOCKED && !(number == META_CENTERING && GET_TRADITION(CH) == TRAD_ADEPT)) {
        send_to_char(CH, "You've already unlocked %s. Select another metamagic to unlock: ", metamagic[number]);
      } else if (!can_select_metamagic(CH, number)) {
        send_to_char("Your tradition/apect/initiation combination isn't able to learn that metamagic technique. Select another metamagic to learn: ", CH);
      } else {
        init_cost(CH, TRUE);
        SET_METAMAGIC(CH, number, GET_METAMAGIC(CH, number) + 1);
        GET_GRADE(CH)++;
        GET_SETTABLE_REAL_MAG(CH) += 100;
        if (GET_TRADITION(CH) == TRAD_ADEPT)
          GET_PP(CH) += 100;
        send_to_char(CH, "You feel yourself grow closer to the astral plane as you become ready to learn %s.\r\n", metamagic[number]);
        STATE(d) = CON_PLAYING;
        PLR_FLAGS(CH).RemoveBit(PLR_INITIATE);
      }
      break;

  }
}

ACMD(do_masking)
{
  FAILURE_CASE(GET_TRADITION(ch) == TRAD_MUNDANE, "Sorry, only awakened folks can use the Masking metamagic.");
  FAILURE_CASE(GET_METAMAGIC(ch, META_MASKING) < METAMAGIC_STAGE_LEARNED, "You don't know enough about the Masking metamagic.");
  
  skip_spaces(&argument);
  if (!*argument) {
    if (!GET_MASKING(ch))
      send_to_char("You aren't masking anything.\r\n", ch);
    else {
      send_to_char("You are masking: \r\n", ch);
      if (IS_SET(GET_MASKING(ch), MASK_COMPLETE))
        send_to_char("  Awakened State\r\n", ch);
      if (IS_SET(GET_MASKING(ch), MASK_INIT))
        send_to_char("  Initiation Grades\r\n", ch);
      if (IS_SET(GET_MASKING(ch), MASK_DUAL))
        send_to_char("  Perceiving State\r\n", ch);
    }
  } else if (is_abbrev(argument, "initiation")) {
    TOGGLE_BIT(GET_MASKING(ch), MASK_INIT);
    send_to_char(ch, "You will %s mask your initiation grades.\r\n", IS_SET(GET_MASKING(ch), MASK_INIT) ? "now" : "no longer");
  } else if (is_abbrev(argument, "complete")) {
    TOGGLE_BIT(GET_MASKING(ch), MASK_COMPLETE);
    send_to_char(ch, "You will %s mask your awakened state.\r\n", IS_SET(GET_MASKING(ch), MASK_COMPLETE) ? "now" : "no longer");
  } else if (is_abbrev(argument, "dual")) {
    TOGGLE_BIT(GET_MASKING(ch), MASK_DUAL);
    send_to_char(ch, "You will %s mask your perceiving state.\r\n", IS_SET(GET_MASKING(ch), MASK_DUAL) ? "now" : "no longer");
  } else send_to_char("What do you wish to mask?\r\n", ch);
}

bool _spell_is_sustained_with_no_spirit_or_focus(struct sustain_data *spell) {
  // Must be of SUSTAINED duration.
  if (spells[spell->spell].duration != SUSTAINED)
    return FALSE;

  // This can't be sustained by a spirit / elemental.
  if (spell->spirit)
    return FALSE;

  // This can't be sustained by a focus.
  if (spell->focus)
    return FALSE;

  return TRUE;
}

ACMD(do_focus)
{
  FAILURE_CASE(GET_TRADITION(ch) != TRAD_ADEPT, "Sorry, only Adepts can be living focuses.");
  FAILURE_CASE(!GET_POWER(ch, ADEPT_LIVINGFOCUS), "You don't have the Living Focus power.");

  skip_spaces(&argument);
  if (!*argument) {
    FAILURE_CASE(GET_SUSTAINED_NUM(ch), "You are already sustaining a spell.");
    FAILURE_CASE(!GET_SUSTAINED(ch), "You are not affected by any spells.");

    struct sustain_data *spell = GET_SUSTAINED(ch);
    for (; spell; spell = spell->next) {
      // This can't be a is_caster_record record (must be affecting us)
      if (spell->is_caster_record)
        continue;

      // Must meet our constraints.
      if (!_spell_is_sustained_with_no_spirit_or_focus(spell))
        continue;

      // We think we found one: Validate that it's not sustained on the is_caster_record's end as well.
      bool spell_is_valid_target = FALSE;
      for (struct sustain_data *ospell = GET_SUSTAINED(spell->other); ospell; ospell = ospell->next) {
        // Look for a matching spell (same idnum, cast on us)
        if (ospell->idnum == spell->idnum && ospell->other == ch) {
          // Found it: Check qualifiers, then stop iterating (this is the matching spell record)
          spell_is_valid_target = _spell_is_sustained_with_no_spirit_or_focus(ospell);
          break;
        }
      }

      // We found a valid one-- break off.
      if (spell_is_valid_target)
        break;
    }

    FAILURE_CASE(!spell, "You are not affected by any spells that need sustaining.");

    spell->spirit = ch;
    GET_SUSTAINED_NUM(ch)++;
    GET_SUSTAINED_FOCI(spell->other)++;
    for (struct sustain_data *ospell = GET_SUSTAINED(spell->other); ospell; ospell = ospell->next)
      if (ospell->idnum == spell->idnum && ospell->other == ch) {
        ospell->spirit = ch;
        break;
      }
    strcpy(buf, spells[spell->spell].name);
    if (spell->spell == SPELL_INCATTR || spell->spell == SPELL_INCCYATTR ||
        spell->spell == SPELL_DECATTR || spell->spell == SPELL_DECCYATTR)
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " (%s)", attributes[spell->subtype]);
    send_to_char(ch, "You begin to concentrate on sustaining %s.\r\n", buf);
    send_to_char(spell->other, "You feel a weight lifted from you as someone takes over sustaining your %s spell.\r\n", buf);
  } else if (is_abbrev(argument, "release")) {
    if (!GET_SUSTAINED_NUM(ch)) {
      send_to_char("You aren't sustaining any spells.\r\n", ch);
      return;
    }
    adept_release_spell(ch, FALSE);
  } else if (is_abbrev(argument, "disrupt")) {
    if (!GET_SUSTAINED_NUM(ch)) {
      send_to_char("You aren't sustaining any spells.\r\n", ch);
      return;
    }
    adept_release_spell(ch, TRUE);
  } else send_to_char("Syntax: FOCUS RELEASE (to return spell to caster) or FOCUS DISRUPT (to end spell).\r\n", ch);
}

ACMD(do_metamagic)
{
  if (GET_GRADE(ch) == 0) {
    send_to_char("You are not close enough to the astral plane to have any metamagic powers.\r\n", ch);
    return;
  }
  int i = 0;
  *buf = '\0';
  for (int x = 0; x < META_MAX; x++)
    if (GET_METAMAGIC(ch, x)) {
      i++;
      if (GET_METAMAGIC(ch, x) == METAMAGIC_STAGE_LOCKED) {
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "  ^r%s^n (locked)^n\r\n", metamagic[x]);
      } else if (GET_METAMAGIC(ch, x) == METAMAGIC_STAGE_UNLOCKED) {
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "  ^y%s^n (not learned)^n\r\n", metamagic[x]);
      } else {
        if (x == META_CENTERING && GET_TRADITION(ch) == TRAD_ADEPT) {
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "  ^y%s^n (learned %d/%d)^n\r\n",
                   metamagic[x],
                   GET_METAMAGIC(ch, x) / METAMAGIC_STAGE_LEARNED,
                   (GET_METAMAGIC(ch, x) / METAMAGIC_STAGE_LEARNED) + GET_METAMAGIC(ch, x) % METAMAGIC_STAGE_LEARNED);
        } else {
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "  ^y%s^n (learned)^n\r\n", metamagic[x]);
        }
      }
    }
  if (i > 0)
    send_to_char(ch, "You know the following metamagic techniques:\r\n%s", buf);
  else send_to_char("You don't know any metamagic techniques.\r\n", ch);
}

ACMD(do_cleanse)
{
  if (ch->in_room && IS_SENATOR(ch)) {
    send_to_char(ch, "Purging all background spell storage vars...\r\n");
    ch->in_room->silence[0] = 0;
    ch->in_room->silence[1] = 0;
    ch->in_room->shadow[0] = 0;
    ch->in_room->shadow[1] = 0;
    ch->in_room->light[0] = 0;
    ch->in_room->light[1] = 0;
    ch->in_room->poltergeist[0] = 0;
    ch->in_room->poltergeist[1] = 0;
    send_to_char(ch, "Done. Proceeding with standard cleanse command logic.\r\n");
  }

  FAILURE_CASE(GET_TRADITION(ch) == TRAD_MUNDANE || GET_TRADITION(ch) == TRAD_ADEPT, "Sorry, only mages can use the Cleansing metamagic.");
  FAILURE_CASE(GET_METAMAGIC(ch, META_CLEANSING) < METAMAGIC_STAGE_LEARNED, "You don't know enough about the Cleansing metamagic.");

  if (!force_perception(ch))
    return;
  else if (!GET_SKILL(ch, SKILL_SORCERY))
    send_to_char("You need practical knowledge of sorcery to cleanse the astral plane.\r\n", ch);
  else if (ch->in_veh)
    send_to_char("You'll need to leave your vehicle to attempt to manipulate this area's magical background.\r\n", ch);
  else if (!GET_BACKGROUND_COUNT(ch->in_room))
    send_to_char("The astral plane in this area is calm.\r\n", ch);
  else if (GET_BACKGROUND_COUNT(ch->in_room) > GET_GRADE(ch) || GET_BACKGROUND_COUNT(ch->in_room) > 5)
    send_to_char("Cleansing a disturbance of this magnitude is beyond your abilities.\r\n", ch);
  else if (GET_BACKGROUND_AURA(ch->in_room) == AURA_POWERSITE)
    send_to_char("You cannot cleanse a power site.\r\n", ch);
  else {
    int success = success_test(GET_SKILL(ch, SKILL_SORCERY), GET_BACKGROUND_COUNT(ch->in_room) * 2 + modify_target(ch)), background = GET_BACKGROUND_COUNT(ch->in_room);
    success /= 2;
    if (success <= 0)
      send_to_char("You fail to reduce the astral disturbances in this area.\r\n", ch);
    else {
      GET_SETTABLE_BACKGROUND_COUNT(ch->in_room) = MAX(0, GET_BACKGROUND_COUNT(ch->in_room) - success);
      if (!GET_BACKGROUND_COUNT(ch->in_room)) {
        send_to_char("You temporarily remove all astral disturbances from the area.\r\n", ch);
        snprintf(buf, sizeof(buf), "The astral disturbances in this area completely vanish.\r\n");
      } else {
        send_to_char("You temporarily lower the astral disturbances in the area.\r\n", ch);
        snprintf(buf, sizeof(buf), "The astral disturbances in the are seem to diminish slightly.\r\n");
      }
      for (struct char_data *targ = ch->in_room->people; targ; targ = targ->next_in_room)
        if (ch != targ && SEES_ASTRAL(targ))
          send_to_char(buf, targ);
    }
    spell_drain(ch, 0, background, DEADLY);
  }
}

ACMD(do_think)
{
  struct sustain_data *spell = NULL;
  for (spell = GET_SUSTAINED(ch); spell; spell = spell->next)
    if (spell->spell == SPELL_MINDLINK)
      break;

  if (!*argument) {
    send_to_char(ch, "Syntax: ^WTHINK <message>^n\r\n");
    return;
  }

  skip_spaces(&argument);

  char formatted_think_string[MAX_INPUT_LENGTH + 5];
  snprintf(formatted_think_string, sizeof(formatted_think_string), "%s%s", CAP(argument), ispunct(get_final_character_from_string(argument)) ? "" : ".");

  if (!spell) {
    // RP form: Thinking to yourself. Printed to privileged people in the room to allow for RP adjustment in scenes.
    send_to_char(ch, "You think to yourself, \"%s^n\"\r\n", formatted_think_string);
    for (struct char_data *viewer = ch->in_room ? ch->in_room->people : ch->in_veh->people;
         viewer;
         viewer = (ch->in_room ? viewer->next_in_room : viewer->next_in_veh))
    {
      if (viewer == ch || !AWAKE(viewer))
        continue;

      if (access_level(viewer, LVL_FIXER) || (PRF_FLAGGED(viewer, PRF_QUESTOR) && PRF_FLAGGED(ch, PRF_HIRED))) {
        send_to_char(viewer, "^LOOC Info: %s thinks to %s, \"%s^n\"^n\r\n",
                     GET_CHAR_NAME(ch),
                     GET_PRONOUNS(ch) == PRONOUNS_NEUTRAL ? "themselves" : (GET_PRONOUNS(ch) == PRONOUNS_MASCULINE ? "himself" : "herself"),
                     formatted_think_string);
      }
    }
    return;
  }

  // We don't show communication mindlinks to privileged folks.
  snprintf(buf, sizeof(buf), "^rYou hear $v^r in your mind say, \"%s^r\"^n", formatted_think_string);
  if (!IS_IGNORING(ch->char_specials.mindlink, is_blocking_mindlinks_from, ch)) {
    act(buf, FALSE, ch, 0, ch->char_specials.mindlink, TO_VICT);
    store_message_to_history(ch->char_specials.mindlink->desc, COMM_CHANNEL_SAYS, buf);
  }

  send_to_char(ch, "You think across your mindlink^n, \"%s^n\"\r\n", formatted_think_string);
  store_message_to_history(ch->desc, COMM_CHANNEL_SAYS, buf);
}

int get_spell_affected_successes(struct char_data * ch, int type)
{
  if (!GET_SUSTAINED(ch))
    return 0;

  for (struct sustain_data *hjp = GET_SUSTAINED(ch); hjp; hjp = hjp->next)
    if ((hjp->spell == type) && (hjp->is_caster_record == FALSE))
      return MIN(hjp->success, hjp->force);

  return FALSE;
}

#define CHECK_FOR_CANDIDATE_SPELL(ch_to_check) \
  if (ch_to_check && (ch == ch_to_check || AFF_FLAGGED(ch_to_check, AFF_GROUP))) { \
    for (struct sustain_data *hjp = GET_SUSTAINED(ch_to_check); hjp; hjp = hjp->next) { if ((hjp->spell == spell_type) && (hjp->is_caster_record == TRUE)) { return TRUE; }} \
  }
bool spell_affecting_ch_is_cast_by_ch_or_group_member(struct char_data *ch, int spell_type) {
  CHECK_FOR_CANDIDATE_SPELL(ch);

  if (AFF_FLAGGED(ch, AFF_GROUP)) {
    CHECK_FOR_CANDIDATE_SPELL(ch->master);

    for (struct follow_type *f = ch->followers; f; f = f->next) {
      CHECK_FOR_CANDIDATE_SPELL(f->follower);
    }
  }

  return FALSE;
}
#undef CHECK_FOR_CANDIDATE_SPELL

bool focus_is_usable_by_ch(struct obj_data *focus, struct char_data *ch) {
  // Focus or character does not exist.
  if (!focus || !ch)
    return FALSE;

  // Focus is not a focus.
  if (GET_OBJ_TYPE(focus) != ITEM_FOCUS)
    return FALSE;

  // NPCs get the advantage of the foci they're wearing without having to bond them.
  if (IS_NPC(ch))
    return TRUE;

  // Focus not bonded to character.
  if (GET_FOCUS_BONDED_TO(focus) != GET_IDNUM(ch))
    return FALSE;

  // Focus still being bonded.
  if (GET_FOCUS_BOND_TIME_REMAINING(focus))
    return FALSE;

  return TRUE;
}

int get_max_usable_spell_successes(int spell, int force) {
  switch (spell) {
    case SPELL_IMP_INVIS:
    case SPELL_INVIS:
    case SPELL_STEALTH:
    case SPELL_CONFUSION:
    case SPELL_CHAOS:
    case SPELL_HEAL:
    case SPELL_TREAT:
    case SPELL_INCREA:
      return force;
      break;
    case SPELL_COMBATSENSE:
    case SPELL_DECATTR:
    case SPELL_DECCYATTR:
    case SPELL_INCATTR:
    case SPELL_INCCYATTR:
      return 2 * force;
      break;
    default:
      return 1;
  }
}

const char *warn_if_spell_under_potential(struct sustain_data *sust) {
  static char warnbuf[100];
  int required_successes = get_max_usable_spell_successes(sust->spell, sust->force);

  if (sust->success < required_successes) {
    snprintf(warnbuf, sizeof(warnbuf), " ^y(under-strength: successes < %d)^n", required_successes);
  } else {
    strlcpy(warnbuf, "", sizeof(warnbuf));
  }

  return warnbuf;
}

const char *get_spell_name(int spell, int subtype) {
  static char spell_name[100];

  if (spell < SPELL_DEATHTOUCH || spell >= MAX_SPELLS) {
    mudlog_vfprintf(NULL, LOG_SYSLOG, "SYSERR: Received invalid spell type to get_spell_name(%d, %d).", spell, subtype);
    strlcpy(spell_name, "<error>", sizeof(spell_name));
    return spell_name;
  }

  strlcpy(spell_name, spells[spell].name, sizeof(spell_name));

  if (SPELL_HAS_SUBTYPE(spell)) {
    if (subtype == -1) {
      strlcat(spell_name, "Attribute", sizeof(spell_name));
    } else {
      snprintf(ENDOF(spell_name), sizeof(spell_name) - strlen(spell_name), "%s", attributes[subtype]);
    }
  }

  return spell_name;
}

#define SET_POOL_INFO(real_pool, macro_pool, variable) (ch->real_abils.real_pool = (macro_pool) = MAX(0, MIN((variable), total)))
void set_casting_pools(struct char_data *ch, int casting, int drain, int spell_defense, int reflection, bool message) {
  if (!ch) {
    mudlog("SYSERR: Received NULL ch to set_casting_pools!", ch, LOG_SYSLOG, TRUE);
    return;
  }

  if (casting < 0 || drain < 0 || spell_defense < 0 || reflection < 0) {
    mudlog_vfprintf(ch, LOG_SYSLOG, "SYSERR: Received invalid val to set_casting_pools(%s, %d, %d, %d, %d)!", GET_CHAR_NAME(ch), casting, drain, spell_defense, reflection);
    return;
  }

  // GET_MAGIC (total dice available) rather than GET_MAG (magic attribute). No need to divide by 100.
  int total = GET_MAGIC_POOL(ch);

  total -= SET_POOL_INFO(casting_pool, GET_CASTING(ch), casting);
  total -= SET_POOL_INFO(drain_pool, GET_DRAIN(ch), drain);
  total -= SET_POOL_INFO(spell_defense_pool, GET_SDEFENSE(ch), spell_defense);
  if (GET_METAMAGIC(ch, META_REFLECTING) == METAMAGIC_STAGE_LEARNED) {
    total -= SET_POOL_INFO(reflection_pool, GET_REFLECT(ch), reflection);
  } else {
    ch->aff_abils.reflection_pool = GET_REFLECT(ch) = 0;
  }

  // Allocate remainder to casting pool.
  if (total > 0)
    GET_CASTING(ch) += total;

  // Sanity check: If casting has exceeded sorc, push the overflow into drain pool.
  if (GET_CASTING(ch) > GET_SKILL(ch, SKILL_SORCERY)) {
    int delta = GET_CASTING(ch) - GET_SKILL(ch, SKILL_SORCERY);
    ch->real_abils.drain_pool = (GET_DRAIN(ch) += delta);
    ch->real_abils.casting_pool = GET_CASTING(ch) = GET_SKILL(ch, SKILL_SORCERY);
  }

  if (message) {
    snprintf(buf, sizeof(buf), "Pools set as: Casting-%d Drain-%d Defense-%d", GET_CASTING(ch), GET_DRAIN(ch), GET_SDEFENSE(ch));
    if (GET_REFLECT(ch))
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " Reflect-%d", GET_REFLECT(ch));
    strlcat(buf, "\r\n", sizeof(buf));
    send_to_char(buf, ch);
    SendGMCPCharPools(ch);
  }

#ifdef APPLY_DELAY_ON_POOL_CHANGE_IN_COMBAT
  // If they're in combat, add a delay to lessen the pool-cast-pool cheese strat.
  if (message && FIGHTING(ch) || FIGHTING_VEH(ch)) {
    send_to_char(ch, "You shift your concentration, timing it out to avoid creating an opening.\r\n");
    WAIT_STATE(ch, 3);
  }
#endif
}

void _end_all_spells_of_type(int spell, int subtype, struct char_data *ch, bool affect_caster, bool affect_cast_on) {
  bool should_loop = TRUE;

  while (should_loop) {
    should_loop = FALSE;

    for (struct sustain_data *sust = ch->sustained; sust; sust = sust->next) {
      // Don't touch caster records, we only want things affecting ch
      if (sust->is_caster_record && !affect_caster)
        continue;

      if (!sust->is_caster_record && !affect_cast_on)
        continue;

      if (sust->spell == spell && (!subtype || sust->subtype == subtype)) {
        // End the spell, then immediately loop again. There's a chance that the next spell in the list is our caster record, and we don't want to touch that since it's been deleted.
        end_sustained_spell(ch, sust);
        // We only want to loop if this is _not_ an elemental, as elementals only conjure one spell but point back to the caster's spell list.
        should_loop = !IS_PC_CONJURED_ELEMENTAL(ch);
        break;
      }
    }
  }
}

void end_all_sustained_spells_of_type_affecting_ch(int spell, int subtype, struct char_data *ch) {
  _end_all_spells_of_type(spell, subtype, ch, FALSE, TRUE);
}

void end_all_spells_of_type_cast_by_ch(int spell, int subtype, struct char_data *ch) {
  _end_all_spells_of_type(spell, subtype, ch, TRUE, FALSE);
}

void _end_spells_cast_by_or_on_ch(struct char_data *ch, bool keep_sustained_by_other, bool end_spells_cast_by_ch) {
  bool should_loop = TRUE;

  while (should_loop) {
    should_loop = FALSE;

    for (struct sustain_data *sust = ch->sustained; sust; sust = sust->next) {
      if (sust->is_caster_record != end_spells_cast_by_ch)
        continue;

      if (!keep_sustained_by_other || !(sust->focus || sust->spirit)) {
        // End the spell, then immediately loop again. There's a chance that the next spell in the list is our affect record, and we don't want to touch that since it's been deleted.
        end_sustained_spell(ch, sust);
        // We only want to loop if this is _not_ an elemental, as elementals only conjure one spell but point back to the caster's spell list.
        should_loop = !IS_PC_CONJURED_ELEMENTAL(ch);
        break;
      }
    }
  }
}

void end_all_spells_cast_ON_ch(struct char_data *ch, bool keep_sustained_by_other) {
  _end_spells_cast_by_or_on_ch(ch, keep_sustained_by_other, false);
}

void end_all_spells_cast_BY_ch(struct char_data *ch, bool keep_sustained_by_other) {
  _end_spells_cast_by_or_on_ch(ch, keep_sustained_by_other, true);
}

void end_all_sustained_spells(struct char_data *ch) {
  while (ch->sustained) {
    end_sustained_spell(ch, ch->sustained);
  }
}

/*
  exclusive magical actions:
  - summoning a nature spirit (p186)
  - conjuring an elemental (p186; also takes a number of hours equal to force)
  - controlling and banishing
  - projecting
*/

// You can't self-sustain a spell while performing an exclusive magical action.
bool can_take_exclusive_magical_action(struct char_data *ch, const char *message_prefix_or_null_for_no_message) {
  // core p172: pretty much anything projection-related is exclusive
  if (IS_PROJECT(ch)) {
    if (message_prefix_or_null_for_no_message) {
      send_to_char(ch, "%s is an exclusive magical action, so you can't do that while projecting.\r\n", CAP(message_prefix_or_null_for_no_message));
    }
    return false;
  }

  // core p180: banishing is an exclusive complex action
  if (AFF_FLAGGED(ch, AFF_BANISH)) {
    if (message_prefix_or_null_for_no_message) {
      send_to_char(ch, "%s is an exclusive magical action, so you can't do that while banishing.\r\n", CAP(message_prefix_or_null_for_no_message));
    }
    return false;
  }

  // sustaining, while not an exclusive action itself, precludes doing exclusive magical things
  for (struct sustain_data *sust = ch->sustained; sust; sust = sust->next) {
    if (!sust->is_caster_record)
      continue;

    if (!sust->focus && !sust->spirit) {
      if (message_prefix_or_null_for_no_message) {
        send_to_char(ch, "%s is an exclusive magical action, so you can't do that while sustaining a spell.\r\n", CAP(message_prefix_or_null_for_no_message));
      }
      return false;
    }
  }
  return true;
}

// Wipes out the spirit/elemental from character's spirit list, cleans up the mob, and deletes the pointed spirit data.
void delete_spirit_or_elemental_from_entry(struct char_data *ch, struct spirit_data *sdata) {
  // Pop it from the linked list.
  if (sdata == GET_SPIRIT(ch)) {
    GET_SPIRIT(ch) = sdata->next;
  } else {
    for (struct spirit_data *itr = GET_SPIRIT(ch); itr; itr = itr->next) {
      if (itr->next == sdata) {
        itr->next = sdata->next;
        break;
      }
    }
  }

  GET_NUM_SPIRITS(ch)--;

  // Clean up the physical manifestation, if any.
  if (sdata->called) {
    for (struct char_data *mob = character_list; mob; mob = mob->next_in_character_list) {
      if (IS_NPC(mob) && GET_ACTIVE(mob) == GET_IDNUM(ch) && GET_GRADE(mob) == sdata->id) {
        act("Freed from its services, $n returns to the metaplanes", TRUE, mob, 0, ch, TO_NOTVICT);
        extract_char(mob);
        break;
      }
    }
  }

  delete sdata;
}

bool cleanup_excess_elementals(struct char_data *ch) {
  if (ch->desc && GET_SPIRIT(ch) && GET_NUM_SPIRITS(ch) > GET_CHA(ch)){
    send_to_char(ch, "You realize with a dawning sense of horror that your charisma is no longer high enough to allow you to control so many %s, and you quickly set about releasing the weakest.\r\n", GET_TRADITION(ch) == TRAD_HERMETIC ? "elementals" : "spirits");

    while (GET_NUM_SPIRITS(ch) > GET_CHA(ch)) {
      struct spirit_data *lowest_force = GET_SPIRIT(ch);
      // Find the excess elemental with the lowest force (and lowest service count in case of a tie)
      for (struct spirit_data *itr = GET_SPIRIT(ch)->next; itr; itr = itr->next) {
        if (itr->force < lowest_force->force || (itr->force == lowest_force->force && itr->services < lowest_force->services)) {
          lowest_force = itr;
        }
      }

      // Log and clean up.
      mudlog_vfprintf(ch, LOG_SYSLOG, "%s has too many bound %s (qty %d > cha %d), so popping a force-%d %s %s (%d service%s).",
                      GET_CHAR_NAME(ch),
                      GET_TRADITION(ch) == TRAD_HERMETIC ? "elementals" : "spirits",
                      GET_NUM_SPIRITS(ch),
                      GET_CHA(ch),
                      lowest_force->force,
                      CAP((GET_TRADITION(ch) == TRAD_HERMETIC ? elements[lowest_force->type].name : spirits[lowest_force->type].name)),
                      GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit",
                      lowest_force->services,
                      lowest_force->services == 1 ? "" : "s");

      send_to_char(ch, "You release a force-%d %s %s from your services.\r\n",
                   lowest_force->force,
                   CAP((GET_TRADITION(ch) == TRAD_HERMETIC ? elements[lowest_force->type].name : spirits[lowest_force->type].name)),
                   GET_TRADITION(ch) == TRAD_HERMETIC ? "elemental" : "spirit");

      delete_spirit_or_elemental_from_entry(ch, lowest_force);
    }
    GET_ELEMENTALS_DIRTY_BIT(ch) = TRUE;
    SaveChar(ch, GET_LOADROOM(ch));

    return true;
  }
  return false;
}
