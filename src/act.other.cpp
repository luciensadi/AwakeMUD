/*************************************************************************
*   File: act.other.c                                   Part of CircleMUD *
*  Usage: Miscellaneous player-level commands                             *
*                                                                         *
*  All rights reserved.  See license.doc for complete information.        *
*                                                                         *
*  Copyright (C) 1993, 94 by the Trustees of the Johns Hopkins University *
*  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
************************************************************************ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <algorithm>

#include "structs.hpp"
#include "utils.hpp"
#include "comm.hpp"
#include "interpreter.hpp"
#include "handler.hpp"
#include "db.hpp"
#include "newdb.hpp"
#include "house.hpp"
#include "newmagic.hpp"
#include "olc.hpp"
#include "boards.hpp"
#include "screen.hpp"
#include "memory.hpp"
#include "awake.hpp"
#include "constants.hpp"
#include "bullet_pants.hpp"
#include "config.hpp"
#include "newmail.hpp"
#include "ignore_system.hpp"
#include "newhouse.hpp"
#include "quest.hpp"
#include "lifestyles.hpp"
#include "moderation.hpp"
#include "chipjacks.hpp"
#include "player_exdescs.hpp"
#include "gmcp.hpp"

#ifdef GITHUB_INTEGRATION
#include <curl/curl.h>
#include "github_config.hpp"
#endif

bool is_reloadable_weapon(struct obj_data *weapon, int ammotype);

/* extern variables */
extern const char *ctypes[];
extern int ident;
extern class memoryClass *Mem;
extern bool _OVERRIDE_ALLOW_PLAYERS_TO_USE_ROLLS_;

/* extern procedures */
ACMD_CONST(do_say);
SPECIAL(shop_keeper);
SPECIAL(spraypaint);
SPECIAL(johnson);
SPECIAL(anticoagulant);
extern char *how_good(int skill, int percent, bool chipped, int natural);
extern void perform_tell(struct char_data *, struct char_data *, char *);
extern void obj_magic(struct char_data * ch, struct obj_data * obj, char *argument);
extern void end_quest(struct char_data *ch, bool succeeded);
extern bool can_take_obj_from_anywhere(struct char_data *ch, struct obj_data *obj);
extern char *short_object(int virt, int where);
extern bool read_extratext(struct char_data * ch);
extern int return_general(int skill_num);
extern int belongs_to(struct char_data *ch, struct obj_data *obj);
extern void zero_out_magazine_counts(struct obj_data *obj, int max_ammo_remaining);
extern char *make_desc(struct char_data *ch, struct char_data *i, char *buf, int act, bool dont_capitalize_a_an, size_t buf_size);
extern bool does_weapon_have_bayonet(struct obj_data *weapon);
extern void turn_hardcore_on_for_character(struct char_data *ch);
extern void disable_xterm_256(descriptor_t *apDescriptor);
extern void enable_xterm_256(descriptor_t *apDescriptor);
extern void check_quest_destroy(struct char_data *ch, struct obj_data *obj);
extern int get_docwagon_faux_id(struct char_data *ch);
extern unsigned int get_johnson_overall_max_rep(struct char_data *johnson);
extern unsigned int get_johnson_overall_min_rep(struct char_data *johnson);
extern void set_combat_pools(struct char_data *ch, int dodge, int soak, int offense, bool message);

extern bool restring_with_args(struct char_data *ch, char *argument, bool using_sysp);

ACMD(do_quit)
{

  if (subcmd != SCMD_QUIT && !IS_SENATOR(ch)) {
    send_to_char("You have to type quit - no less, to quit!\r\n", ch);
    return;
  }
  void die(struct char_data * ch, idnum_t cause_of_death, bool should_splatter_and_scream);
  struct descriptor_data *d, *next_d;

  if (IS_NPC(ch) || !ch->desc)
    return;

  if (ch->in_veh)
    ch->in_room = get_ch_in_room(ch);

  FAILURE_CASE(GET_POS(ch) == POS_FIGHTING, "No way!  You're fighting for your life!");
  FAILURE_CASE(ROOM_FLAGGED(ch->in_room, ROOM_NOQUIT), "You can't quit here!");

  // Notify rescuees that they're not coming.
  for (struct descriptor_data *d = descriptor_list; d; d = d->next) {
    if (d != ch->desc && d->character && GET_POS(d->character) == POS_MORTALLYW) {
      if (d->character->received_docwagon_ack_from.find(GET_IDNUM(ch)) != d->character->received_docwagon_ack_from.end()) {
        send_to_char(d->character, "Your DocWagon modulator buzzes-- someone with the DocWagon ID %5d is no longer able to respond to your contract.\r\n", get_docwagon_faux_id(ch));
        d->character->received_docwagon_ack_from.erase(d->character->received_docwagon_ack_from.find(GET_IDNUM(ch)));
        mudlog_vfprintf(ch, LOG_GRIDLOG, "%s has dropped %s's DocWagon contract (quit).", GET_CHAR_NAME(ch), GET_CHAR_NAME(d->character));
      }
    }
  }

  if (GET_POS(ch) <= POS_STUNNED) {
    send_to_char("You die before your time...\r\n", ch);
    act("$n gives up the struggle to live...", TRUE, ch, 0, 0, TO_ROOM);
    die(ch, 0, true);
  } else {
    GET_LAST_IN(ch) = GET_ROOM_VNUM(ch->in_room);
    struct room_data *save_room = ch->in_room;
    if (GET_QUEST(ch))
      end_quest(ch, FALSE);

    if (save_room && save_room->apartment && save_room->apartment->can_enter(ch) && !save_room->apartment->is_office()) {
      // Only guests and owners can load back into an apartment; nobody can load back into an office.
      GET_LOADROOM(ch) = save_room->number;
    } else {
      // Your room was invalid for reloading in (not an apartment, etc).
      if (!GET_LOADROOM(ch)) {
        if (PLR_FLAGGED(ch, PLR_NEWBIE))
          GET_LOADROOM(ch) = RM_NEWBIE_LOADROOM;
        else
          GET_LOADROOM(ch) = RM_ENTRANCE_TO_DANTES;
      }
    }
    
    // Setting GET_LAST_IN() is done in save_char().
    
    if(!ch->in_veh)
      act("$n has left the game.", TRUE, ch, 0, 0, TO_ROOM);
    else {
      snprintf(buf, sizeof(buf), "%s has left the game.\r\n", GET_NAME(ch));
      send_to_veh(buf, ch->in_veh, ch, FALSE);
      if (AFF_FLAGGED(ch, AFF_PILOT) || AFF_FLAGGED(ch, AFF_RIG)) {
        send_to_veh("You get a mild case of whiplash as you come to a sudden stop.\r\n",
                    ch->in_veh, ch, FALSE);
        ch->in_veh->cspeed = SPEED_OFF;
        stop_chase(ch->in_veh);
      }
    }
    snprintf(buf, sizeof(buf), "%s has quit the game.", GET_CHAR_NAME(ch));
    mudlog(buf, ch, LOG_CONNLOG, FALSE);
    send_to_char("Later, chummer.\r\n", ch);

    /*
     * kill off all sockets connected to the same player as the one who is
     * trying to quit.  Helps to maintain sanity as well as prevent duping.
     */
    for (d = descriptor_list; d; d = next_d) {
      next_d = d->next;
      if (d == ch->desc)
        continue;
      if (d->character && (GET_IDNUM(d->character) == GET_IDNUM(ch)))
        close_socket(d);
    }

    /* extract_char */
    if (ch->desc)
      STATE(ch->desc) = CON_QMENU;
    extract_char(ch);           /* Char is saved in extract char */
    return;
  }

  // Restore their in_room to NULL since we set it at the beginning of this.
  if (ch->in_veh)
    ch->in_room = NULL;
}

/* generic function for commands which are normally overridden by
   special procedures - i.e., shop commands, mail commands, etc. */
ACMD_CONST(do_not_here) {
  ACMD_DECLARE(do_not_here);
  do_not_here(ch, NULL, 0, 0);
}

ACMD(do_not_here)
{
  send_to_char("Sorry, but you cannot do that here!\r\n", ch);
}

ACMD(do_sneak)
{
  if (IS_AFFECTED(ch, AFF_SNEAK)) {
    AFF_FLAGS(ch).RemoveBit(AFF_SNEAK);
    send_to_char("You stop sneaking around.\r\n", ch);
    return;
  }

  FAILURE_CASE(GET_POS(ch) != POS_STANDING, "You must be standing to sneak.");

  if (AFF_FLAGGED(ch, AFF_LEVITATE) && !number(0, 10000)) {
    send_to_char("You realize you've been making whooshing noises with your mouth while levitating around, so you concentrate on not doing that for a while.\r\n", ch);
  } else {
    send_to_char("You begin to move with stealth.\r\n", ch);
  }
  AFF_FLAGS(ch).SetBit(AFF_SNEAK);
}

ACMD(do_steal)
{
  struct char_data *vict;
  struct obj_data *obj;
  char vict_name[MAX_INPUT_LENGTH];
  char obj_name[MAX_INPUT_LENGTH];
  int eq_pos;

  if (PLR_FLAGGED(ch, PLR_NOT_YET_AUTHED)) {
    send_to_char(ch, "You cannot steal items until you are authed.\r\n");
    return;
  }

  if (!IS_SENATOR(ch) && GET_POS(ch) < POS_STANDING) {
    switch (GET_POS(ch)) {
      case POS_DEAD:
        send_to_char("Lie still; you are DEAD!!! :-(\r\n", ch);
        mudlog("WARNING: Dead character is still trying to perform actions.", ch, LOG_SYSLOG, TRUE);
        break;
      case POS_MORTALLYW:
        send_to_char("You are in a pretty bad shape! You can either wait for help, or give up by typing ^WDIE^n.\r\n", ch);
        break;
      case POS_STUNNED:
        send_to_char("All you can do right now is think about the stars! You can either wait to recover, or give up by typing ^WDIE^n.\r\n", ch);
        break;
      case POS_SLEEPING:
        send_to_char("In your dreams, or what?\r\n", ch);
        break;
      case POS_RESTING:
        send_to_char("Nah... You feel too relaxed to do that..\r\n", ch);
        break;
      case POS_SITTING:
      case POS_LYING:
        send_to_char("Maybe you should get on your feet first?\r\n", ch);
        break;
      case POS_FIGHTING:
        send_to_char("No way!  You're fighting for your life!\r\n", ch);
        break;
    }
    return;
  }

  ACMD_DECLARE(do_gen_comm);

  argument = one_argument(argument, obj_name);
  one_argument(argument, vict_name);

  if (!(vict = get_char_room_vis(ch, vict_name)))
    send_to_char("Steal what from who?\r\n", ch);
  else if (vict == ch)
    send_to_char("Come on now, that's rather stupid!\r\n", ch);
  else if (!IS_NPC(vict) && GET_LEVEL(ch) < GET_LEVEL(vict))
    send_to_char("You can't steal from someone that powerful.\r\n", ch);
  else if (!IS_SENATOR(ch) && !IS_NPC(vict))
    send_to_char("You can only steal from NPCs.\r\n", ch);
  else if (!IS_SENATOR(ch) && (AWAKE(vict) || IS_IGNORING(vict, is_blocking_ic_interaction_from, ch)))
    send_to_char("That would be quite a feat.\r\n", ch);
  else {
    if (!(obj = get_obj_in_list_vis(ch, obj_name, vict->carrying))) {
      if (!IS_SENATOR(ch)) {
        send_to_char(ch, "You don't see '%s' in their inventory.\r\n", obj_name);
        return;
      }
      for (eq_pos = 0; eq_pos < NUM_WEARS; eq_pos++)
        if (GET_EQ(vict, eq_pos) &&
            (isname(obj_name, GET_EQ(vict, eq_pos)->text.keywords)) &&
            CAN_SEE_OBJ(ch, GET_EQ(vict, eq_pos))) {
          obj = GET_EQ(vict, eq_pos);
          break;
        }
      if (!obj) {
        snprintf(buf, sizeof(buf), "$E hasn't got %s.", obj_name);
        act(buf, FALSE, ch, 0, vict, TO_CHAR);
        return;
      } else {                  /* It is equipment */
        send_to_char(ch, "You unequip %s and steal it.\r\n", GET_OBJ_NAME(obj));
        obj_to_char(unequip_char(vict, eq_pos, TRUE), ch);
        char *representation = generate_new_loggable_representation(obj);
        snprintf(buf, sizeof(buf), "%s steals from %s: %s", GET_CHAR_NAME(ch), GET_CHAR_NAME(vict), representation);
        mudlog(buf, ch, IS_OBJ_STAT(obj, ITEM_EXTRA_WIZLOAD) ? LOG_WIZITEMLOG : LOG_CHEATLOG, TRUE);
        delete [] representation;
      }
    } else {                    /* obj found in inventory */
      if ((IS_CARRYING_N(ch) + 1 < CAN_CARRY_N(ch))) {
        if ((IS_CARRYING_W(ch) + GET_OBJ_WEIGHT(obj)) < CAN_CARRY_W(ch)) {
          if (!(CAN_WEAR(obj, ITEM_WEAR_TAKE)))
            send_to_char("You can't take that.\r\n", ch);
          else {
            if (!IS_NPC(vict)) {
              char *representation = generate_new_loggable_representation(obj);
              mudlog_vfprintf(ch,
                              IS_OBJ_STAT(obj, ITEM_EXTRA_WIZLOAD) ? LOG_WIZITEMLOG : LOG_CHEATLOG,
                              "%s steals from %s: %s",
                              GET_CHAR_NAME(ch),
                              GET_CHAR_NAME(vict),
                              representation);
              delete [] representation;
            }

            obj_from_char(obj);
            // Match NPC death behavior: cap magazine ammo to 1 round
            if (IS_NPC(vict)) {
              zero_out_magazine_counts(obj, 1);
            }
            obj_to_char(obj, ch);
            send_to_char(ch, "You filch %s from %s!\r\n", GET_OBJ_NAME(obj), GET_NAME(vict));
            if (GET_LEVEL(ch) < LVL_BUILDER)
              act("$n steals $p from $N's unconscious body.", TRUE, ch, obj, vict, TO_ROOM);
          }
        } else
          send_to_char(ch, "%s weighs too much!\r\n", GET_OBJ_NAME(obj));
      } else
        send_to_char("You cannot carry that much.\r\n", ch);
    }
  }
}

ACMD(do_practice)
{
  if (subcmd == SCMD_UNPRACTICE)
    send_to_char("Sorry, that feature is only available in the skills annex of character generation.\r\n", ch);
  else
    send_to_char("You can only practice skills through a teacher.  (Use the 'skills' command\r\nto see which skills you know)\r\n", ch);
}

ACMD(do_train)
{
  if (subcmd == SCMD_UNTRAIN)
    send_to_char("Sorry, that feature is only available when standing by Neil the Trainer during character generation.\r\n", ch);
  else
    send_to_char("You can only train with a trainer.\r\n", ch);
}

ACMD(do_visible)
{
  void appear(struct char_data * ch);

  bool has_become_visible = FALSE;

  if (affected_by_spell(ch, SPELL_INVIS) || affected_by_spell(ch, SPELL_IMP_INVIS)) {
    appear(ch);
    send_to_char("You break the spell of invisibility.\r\n", ch);
    has_become_visible = TRUE;
  }

  if (GET_INVIS_LEV(ch) > 0) {
    GET_INVIS_LEV(ch) = 0;
    send_to_char("You release your staff invisibility.\r\n", ch);
    has_become_visible = TRUE;
  }

  if (!has_become_visible)
    send_to_char("You are already visible.\r\n", ch);
}

ACMD(do_title)
{
  skip_spaces(&argument);
  delete_doubledollar(argument);

#ifdef IS_BUILDPORT
  send_to_char("Titles are disabled on the buildport.\r\n", ch);
  return;
#else
  if (IS_NPC(ch))
    send_to_char("Your title is fine... go away.\r\n", ch);
  else if (PLR_FLAGGED(ch, PLR_NOTITLE))
    send_to_char("You can't title yourself.\r\n", ch);
  else if (strstr((const char *)argument, "(") || strstr((const char *)argument, ")"))
    send_to_char("Titles can't contain the ( or ) characters.\r\n", ch);
  else if (strlen(argument) > (MAX_TITLE_LENGTH - 2)) {
    snprintf(buf, sizeof(buf), "Sorry, titles can't be longer than %d characters.\r\n",
            MAX_TITLE_LENGTH - 2);
    send_to_char(buf, ch);
  } else {
    skip_spaces(&argument);
    strlcat(argument, "^n", sizeof(buf));
    set_title(ch, argument, TRUE);
    send_to_char(ch, "Okay, you're now %s%s%s %s.\r\n", GET_PRETITLE(ch), GET_PRETITLE(ch) && *(GET_PRETITLE(ch)) ? " " : "", GET_CHAR_NAME(ch), GET_TITLE(ch));
  }
#endif
}

int perform_group(struct char_data *ch, struct char_data *vict)
{
  if (IS_AFFECTED(vict, AFF_GROUP) || !CAN_SEE(ch, vict) || (!IS_SENATOR(ch) && IS_SENATOR(vict)))
    return 0;
  
  if (ch != vict && GET_QUEST(ch) && GET_QUEST(ch) == GET_QUEST(vict)) {
    send_to_char("You can't group with people who are on the same job as you.\r\n", ch);
    return 1;
  }

  AFF_FLAGS(vict).SetBit(AFF_GROUP);

  if (ch == vict) {
    send_to_char("You are now a member of your own group.\r\n", ch);
  } else {
    act("$N is now a member of your group.", FALSE, ch, 0, vict, TO_CHAR);
    act("You are now a member of $n's group.", FALSE, ch, 0, vict, TO_VICT);
    act("$N is now a member of $n's group.", FALSE, ch, 0, vict, TO_NOTVICT);
  }

  return 1;
}

void print_group(struct char_data *ch)
{
  struct char_data *k;
  struct follow_type *f;

  if (!IS_AFFECTED(ch, AFF_GROUP))
    send_to_char("But you are not the member of a group!\r\n", ch);
  else
  {
    send_to_char("Your group consists of:\r\n", ch);

    k = (ch->master ? ch->master : ch);

    if (IS_AFFECTED(k, AFF_GROUP)) {
      snprintf(buf, sizeof(buf), "     [%3dP %3dM] %-20s (Head of group)\r\n",
              (int)(GET_PHYSICAL(k) / 100), (int)(GET_MENTAL(k) / 100),
              k == ch ? "You" : GET_NAME(k));
      send_to_char(buf, ch);
    }

    for (f = k->followers; f; f = f->next) {
      if (!IS_AFFECTED(f->follower, AFF_GROUP))
        continue;

      if (f->follower == ch) {
        send_to_char(ch, "     [%3dP %3dM] You",
                     (int)(GET_PHYSICAL(f->follower) / 100),
                     (int)(GET_MENTAL(f->follower) / 100));
      } else {
        snprintf(buf, sizeof(buf), "     [%3dP %3dM] $N",
                (int)(GET_PHYSICAL(f->follower) / 100),
                (int)(GET_MENTAL(f->follower) / 100));
        act(buf, FALSE, ch, 0, f->follower, TO_CHAR);
      }
    }
  }
}

ACMD(do_group)
{
  struct char_data *vict;
  struct follow_type *f;
  int found;

  one_argument(argument, buf);

  if (!*buf) {
    print_group(ch);
    return;
  }

  FAILURE_CASE(ch->master, "You can't enroll group members while following someone.");

  if (!str_cmp(buf, "all")) {
    perform_group(ch, ch);
    for (found = 0, f = ch->followers; f; f = f->next)
      found += perform_group(ch, f->follower);
    if (!found)
      send_to_char("Everyone following you is already in your group.\r\n", ch);
    return;
  }

  if (!(vict = get_char_room_vis(ch, buf)))
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", buf);
  else if ((vict->master != ch) && (vict != ch))
    act("$N must follow you to enter your group.", FALSE, ch, 0, vict, TO_CHAR);
  else {
    if (!IS_AFFECTED(vict, AFF_GROUP)) {
      perform_group(ch, ch);
      perform_group(ch, vict);
    } else {
      if (ch != vict)
        act("$N is no longer a member of your group.", FALSE, ch, 0, vict, TO_CHAR);
      act("You have been kicked out of $n's group!", FALSE, ch, 0, vict, TO_VICT);
      act("$N has been kicked out of $n's group!", FALSE, ch, 0, vict, TO_NOTVICT);
      AFF_FLAGS(vict).RemoveBit(AFF_GROUP);
    }
  }
}

ACMD(do_ungroup)
{
  struct follow_type *f, *next_fol;
  struct char_data *tch;
  void stop_follower(struct char_data * ch);

  one_argument(argument, buf);

  if (!*buf) {
    if (ch->master || !(IS_AFFECTED(ch, AFF_GROUP))) {
      send_to_char("But you lead no group!\r\n", ch);
      return;
    }
    snprintf(buf2, sizeof(buf2), "%s has disbanded the group.\r\n", GET_NAME(ch));
    for (f = ch->followers; f; f = next_fol) {
      next_fol = f->next;

      if (IS_SPIRIT(f->follower) && GET_ACTIVE(f->follower) == GET_IDNUM(ch))
        continue;

      if (IS_AFFECTED(f->follower, AFF_GROUP)) {
        AFF_FLAGS(f->follower).RemoveBit(AFF_GROUP);
        send_to_char(buf2, f->follower);
        stop_follower(f->follower);
      }
    }

    AFF_FLAGS(ch).RemoveBit(AFF_GROUP);
    send_to_char("You disband the group.\r\n", ch);
    return;
  }
  if (!(tch = get_char_room_vis(ch, buf))) {
    send_to_char("There is no such person!\r\n", ch);
    return;
  }
  if (tch->master != ch) {
    send_to_char(ch, "%s is not following you!\r\n", capitalize(GET_CHAR_NAME(tch)));
    return;
  }

  if (!IS_AFFECTED(tch, AFF_GROUP)) {
    send_to_char(ch, "%s isn't in your group.\r\n", capitalize(GET_CHAR_NAME(tch)));
    return;
  }

  AFF_FLAGS(tch).RemoveBit(AFF_GROUP);

  act("$N is no longer a member of your group.", FALSE, ch, 0, tch, TO_CHAR);
  act("You have been kicked out of $n's group!", FALSE, ch, 0, tch, TO_VICT);
  act("$N has been kicked out of $n's group!", FALSE, ch, 0, tch, TO_NOTVICT);

  stop_follower(tch);
}

ACMD(do_report)
{
  struct char_data *k;
  struct follow_type *f;

  if (!IS_AFFECTED(ch, AFF_GROUP)) {
    send_to_char("But you are not a member of any group!\r\n", ch);
    return;
  }
  snprintf(buf, sizeof(buf), "%s reports: %d/%dP, %d/%dM\r\n", GET_NAME(ch),
          (int)(GET_PHYSICAL(ch) / 100), (int)(GET_MAX_PHYSICAL(ch) / 100),
          (int)(GET_MENTAL(ch) / 100), (int)(GET_MAX_MENTAL(ch) / 100));

  CAP(buf);

  k = (ch->master ? ch->master : ch);

  for (f = k->followers; f; f = f->next)
    if (IS_AFFECTED(f->follower, AFF_GROUP) && f->follower != ch)
      send_to_char(buf, f->follower);
  if (k != ch)
    send_to_char(buf, k);
  send_to_char("You report to the group.\r\n", ch);
}

ACMD(do_patch)
{
  struct char_data *vict;
  struct obj_data *patch;
  half_chop(argument, arg, buf, sizeof(buf));

  if (!*arg || !*buf) {
    send_to_char("Who do you want to patch and with what?\r\n", ch);
    return;
  }

  if (!(patch = get_obj_in_list_vis(ch, arg, ch->carrying))) {
    send_to_char(ch, "You don't seem to have a '%s'.\r\n", arg);
    return;
  }
  if (!(vict = get_char_room_vis(ch, buf)) || IS_IGNORING(vict, is_blocking_ic_interaction_from, ch)) {
    send_to_char(ch, "There doesn't seem to be %s '%s' here.\r\n", AN(buf), buf);
    return;
  }
  if (IS_ASTRAL(vict)) {
    send_to_char(ch, "You're going to have a hard time patching an astral being.\r\n");
    return;
  }

  if (GET_EQ(vict, WEAR_PATCH)) {
    if (vict == ch)
      send_to_char("You already have a patch applied.\r\n", ch);
    else
      act("$N already has a patch applied.", FALSE, ch, 0, vict, TO_CHAR);
    return;
  }
  if (IS_NPC(vict) && (mob_index[GET_MOB_RNUM(vict)].func == shop_keeper
                       || mob_index[GET_MOB_RNUM(vict)].sfunc == shop_keeper
                       || mob_index[GET_MOB_RNUM(vict)].func == johnson
                       || mob_index[GET_MOB_RNUM(vict)].sfunc == johnson
                       || MOB_FLAGGED(vict,MOB_NOKILL))) {
    send_to_char("You can't patch that...\r\n", ch);
    return;
  }
  if (GET_PATCH_RATING(patch) < 1) {
    send_to_char(ch, "%s seems to be defective...\r\n", capitalize(GET_OBJ_NAME(patch)));
    return;
  }
  if (GET_OBJ_TYPE(patch) != ITEM_PATCH) {
    send_to_char(ch, "%s is not a patch.\r\n", capitalize(GET_OBJ_NAME(patch)));
    return;
  }
  switch (GET_PATCH_TYPE(patch)) {
    case PATCH_ANTIDOTE:                          // antidote
      if (vict == ch)
        act("You slap $p on your shoulder.", FALSE, ch, patch, 0, TO_CHAR);
      else {
        act("You slap $p on $N's shoulder.", FALSE, ch, patch, vict, TO_CHAR);
        act("$n slaps $p on your shoulder.", FALSE, ch, patch, vict, TO_VICT);
        act("$n slaps $p on $N's shoulder.", FALSE, ch, patch, vict, TO_NOTVICT);
      }
      obj_from_char(patch);
      GET_EQ(vict, WEAR_PATCH) = patch;
      patch->worn_by = vict;
      patch->worn_on = WEAR_PATCH;
      GET_PATCH_TICKS_LEFT(patch) = INITIAL_PATCH_DURATION;
      break;
    case PATCH_STIM:                          // stim
      if (vict != ch) {
        send_to_char("You can only use stim patches on yourself.\r\n", ch);
        return;
      }
      if (GET_MAG(vict) > 0) {
        send_to_char("Magically-active beings can lose magic from stim patches, so stim patches are only for mundane characters.\r\n", ch);
        return;
      }

      act("You slap $p on your shoulder and feel more aware.", FALSE, ch, patch, 0, TO_CHAR);
      act("$n slaps $p on $s shoulder and appears more aware.", TRUE, ch, patch, 0, TO_ROOM);
      GET_MENTAL(ch) = MIN(GET_MAX_MENTAL(ch), GET_MENTAL(ch) + (GET_PATCH_RATING(patch) * 100));
      obj_from_char(patch);
      GET_EQ(vict, WEAR_PATCH) = patch;
      patch->worn_by = vict;
      patch->worn_on = WEAR_PATCH;
      GET_PATCH_TICKS_LEFT(patch) = INITIAL_PATCH_DURATION;
      break;
    case PATCH_TRANQ:                          // tranq
      if (GET_POS(vict) == POS_FIGHTING) {
        send_to_char("You can't put a tranq patch on someone in combat!\r\n", ch);
        return;
      }
      if (vict == ch) {
        send_to_char("Tranq-patching yourself isn't the best idea.\r\n", ch);
        return;
      }
      if (GET_POS(vict) > POS_SLEEPING) {
        if (resisted_test(GET_QUI(ch), GET_QUI(vict) - GET_POS(vict) + POS_STANDING, GET_QUI(vict),
                          GET_QUI(ch) - GET_POS(ch) + POS_STANDING) <= 0) {
          act("$N nimbly dodges your attempt to put $p on $M.", FALSE, ch, patch, vict, TO_CHAR);
          act("You nimbly dodge $n's attempt to put $p on you.", FALSE, ch, patch, vict, TO_VICT);
          act("$N nimbly dodges $n's attempt to put $p on $M.", FALSE, ch, patch, vict, TO_NOTVICT);
          if (IS_NPC(vict) || (IS_NPC(ch) && !IS_NPC(vict))) {
            set_fighting(vict, ch);
            set_fighting(ch, vict);
          }
          return;
        } else {
          act("You slap $p on $N before $E has a chance to move!", FALSE, ch, patch, vict, TO_CHAR);
          act("$n slaps $p on you before you can get out of the way!", FALSE, ch, patch, vict, TO_VICT);
          act("$n slaps $p on $N before $E has a chance to move!", FALSE, ch, patch, vict, TO_NOTVICT);
          if (IS_NPC(vict) || (IS_NPC(ch) && !IS_NPC(vict))) {
            set_fighting(vict, ch);
            set_fighting(ch, vict);
          }
        }
      } else {
        act("You slap $p on $N.", FALSE, ch, patch, vict, TO_CHAR);
        act("$n slaps $p on $N.", FALSE, ch, patch, vict, TO_NOTVICT);
      }
      obj_from_char(patch);
      GET_EQ(vict, WEAR_PATCH) = patch;
      patch->worn_by = vict;
      patch->worn_on = WEAR_PATCH;
      GET_PATCH_TICKS_LEFT(patch) = 0;  // instant effect
      break;
    case PATCH_TRAUMA:                          // trauma
      if (GET_POS(vict) >= POS_STUNNED) {
        send_to_char("Now where's the sense in that?\r\n", ch);
        return;
      }
      act("You slap $p over $N's heart.", FALSE, ch, patch, vict, TO_CHAR);
      act("$n slaps $p over $N's heart.", FALSE, ch, patch, vict, TO_NOTVICT);
      obj_from_char(patch);
      GET_EQ(vict, WEAR_PATCH) = patch;
      patch->worn_by = vict;
      patch->worn_on = WEAR_PATCH;
      GET_PATCH_TICKS_LEFT(patch) = 0; // instant effect
      break;
    default:
      act("$p seems to be defective.", FALSE, ch, patch, 0, TO_CHAR);
      snprintf(buf, sizeof(buf), "Illegal patch type - object #%ld", GET_OBJ_VNUM(patch));
      mudlog(buf, ch, LOG_SYSLOG, TRUE);
      break;
  }
}

ACMD(do_use)
{
  struct obj_data *obj, *corpse;
  struct char_data *tmp_char;

  if (IS_ASTRAL(ch)) {
    send_to_char("You cannot interact with physical objects.\r\n", ch);
    return;
  }

  half_chop(argument, arg, buf, sizeof(buf));
  if (!*arg) {
    send_to_char(ch, "What do you want to %s?\r\n", CMD_NAME);
    return;
  }

  if (!(obj = get_obj_in_list_vis(ch, arg, ch->carrying))) {
    send_to_char(ch, "You don't have a '%s'.\r\n", arg);
    return;
  }

  if (GET_OBJ_TYPE(obj) == ITEM_MONEY && GET_OBJ_VAL(obj, 1)) {
    generic_find(buf, FIND_OBJ_INV | FIND_OBJ_ROOM, ch, &tmp_char, &corpse);
    if (!corpse)
      act("Use $p on what?", FALSE, ch, obj, 0, TO_CHAR);
    else if (GET_OBJ_VAL(obj, 2) == 1)
      send_to_char("You can't use that type of credstick.\r\n", ch);
    else if (!GET_OBJ_VAL(obj, 4) || belongs_to(ch, obj))
      send_to_char("And why would you need to do that?\r\n", ch);
    else if (!IS_OBJ_STAT(corpse, ITEM_EXTRA_CORPSE))
      send_to_char("And how, pray tell, would that work?\r\n", ch);
    else if (GET_OBJ_VAL(obj, 3) || GET_OBJ_VAL(obj, 4) != GET_OBJ_VAL(corpse, 5)) {
      if (GET_OBJ_VAL(obj, 2) == 2) {
        act("You press $p against its thumb, but the display flashes red.",
            FALSE, ch, obj, 0, TO_CHAR);
        act("$n holds $p against $P's thumb.", TRUE, ch, obj, corpse, TO_ROOM);
      } else {
        act("After scanning the retina, $p's display flashes red.", FALSE,
            ch, obj, 0, TO_CHAR);
        act("$n scans $P's retina with $p.", TRUE, ch, obj, corpse, TO_ROOM);
      }
    } else {
      if (GET_OBJ_VAL(obj, 2) == 2) {
        act("You press $p against its thumb, and the display flashes green.", FALSE,
            ch, obj, 0, TO_CHAR);
        act("$n holds $p against $P's thumb.", TRUE, ch, obj, corpse, TO_ROOM);
      } else {
        act("After scanning the retina, $p's display flashes green.", FALSE,
            ch, obj, 0, TO_CHAR);
        act("$n scans $P's retina with $p.", TRUE, ch, obj, corpse, TO_ROOM);
      }
      GET_OBJ_VAL(obj, 3) = 0;
      GET_OBJ_VAL(obj, 4) = 0;
    }
    return;
  } else if (GET_OBJ_TYPE(obj) == ITEM_DRUG) {
    if (do_drug_take(ch, obj))
      return;
  } else if (GET_OBJ_SPEC(obj) && GET_OBJ_SPEC(obj) == anticoagulant) {
    for (struct obj_data *bio = ch->bioware; bio; bio = bio->next_content) {
      if (GET_BIOWARE_TYPE(bio) == BIO_PLATELETFACTORY) {
        GET_BIOWARE_PLATELETFACTORY_DATA(bio) = 36;
        GET_BIOWARE_PLATELETFACTORY_DIFFICULTY(bio) = 0;
        break;
      }
    }
    send_to_char("You take the aspirin.\r\n", ch);
    extract_obj(obj);
  }
  else send_to_char("You can't do anything different with that.\r\n", ch);
}

ACMD(do_wimpy)
{
  int wimp_lev;

  one_argument(argument, arg);

  if (!*arg) {
    if (GET_WIMP_LEV(ch)) {
      snprintf(buf, sizeof(buf), "Your current wimp level is %d hit points.\r\n",
              GET_WIMP_LEV(ch));
      send_to_char(buf, ch);
      return;
    } else {
      send_to_char("You aren't currently planning to wimp out of fights. You can change this by typing WIMPY [health level to flee at].\r\n", ch);
      return;
    }
  }
  if (isdigit(*arg)) {
    if ((wimp_lev = atoi(arg))) {
      if (wimp_lev < 0) {
        send_to_char("You're not 100% certain, but you're pretty sure you won't be able to run away when you're dead.\r\n", ch);
        return;
      }

      if (wimp_lev > ((int)(GET_MAX_PHYSICAL(ch) / 100) >> 1)) {
        send_to_char(ch, "You can't set your wimp level above %d.\r\n", ((int)(GET_MAX_PHYSICAL(ch) / 100) >> 1));
        return;
      }

      snprintf(buf, sizeof(buf), "Okay, you'll wimp out if you drop below %d physical or mental.\r\n",
              wimp_lev);
      send_to_char(buf, ch);
      GET_WIMP_LEV(ch) = wimp_lev;
    } else {
      send_to_char("Okay, you'll now tough out fights to the bitter end.\r\n", ch);
      GET_WIMP_LEV(ch) = 0;
    }
    snprintf(buf, sizeof(buf), "UPDATE pfiles SET WimpLevel=%d WHERE idnum=%ld;", GET_WIMP_LEV(ch), GET_IDNUM(ch));
    mysql_wrapper(mysql, buf);
  } else
    send_to_char("Specify the threshold you want to wimp out at. (0 to disable)\r\n", ch);

  return;

}

// AKA do_prompt
ACMD(do_display)
{
  struct char_data *tch;
  char arg_with_prepared_quotes[MAX_PROMPT_LENGTH * 2];

  if (IS_NPC(ch) && !ch->desc->original) {
    send_to_char("NPCs don't need prompts.  Go away.\r\n", ch);
    return;
  } else
    tch = (ch->desc->original ? ch->desc->original : ch);

  skip_spaces(&argument);
  delete_doubledollar(argument);

  if (!*argument) {
    send_to_char(ch, "Current prompt:\r\n%s\r\n", double_up_color_codes(GET_PROMPT(tch)));
    return;
  }

  if (strlen(argument) > MAX_PROMPT_LENGTH) {
    send_to_char(ch, "Customized prompts are limited to %d characters.\r\n", MAX_PROMPT_LENGTH);
    return;
  }

  if (PRF_FLAGGED(ch, PRF_SUPPRESS_PROMPT_CHANGE)) {
    send_to_char(ch, "OK.\r\n");
  } else {
    send_to_char(ch, "OK, changing your prompt. In case you need it back, your previous prompt was:^c  %s^n\r\n", double_up_color_codes(GET_PROMPT(ch)));
  }

  prepare_quotes(arg_with_prepared_quotes, argument, sizeof(arg_with_prepared_quotes) / sizeof(arg_with_prepared_quotes[0]));

  DELETE_ARRAY_IF_EXTANT(GET_PROMPT(tch));
  GET_PROMPT(tch) = str_dup(argument);
  snprintf(buf, sizeof(buf), "UPDATE pfiles SET%sPrompt='%s' WHERE idnum=%ld;", PLR_FLAGGED((ch), PLR_MATRIX) ? " Matrix" : " ", arg_with_prepared_quotes, GET_IDNUM(ch));
  mysql_wrapper(mysql, buf);
}

ACMD(do_gen_write)
{
  FILE *fl;
  char *tmp;
  const char *filename;
  struct stat fbuf;
  extern int max_filesize;
  time_t ct;

  if(PLR_FLAGGED(ch, PLR_NOT_YET_AUTHED)) {
    send_to_char("You must be Authorized to use that command.\r\n", ch);
    return;
  }

#ifdef DISABLED_CHECK___IS_BUILDPORT
  send_to_char("That command is disabled on the buildport. Please file ideas etc on the main port!\r\n", ch);
  return;
#endif

  const char *cmd_name = "Error";

  switch (subcmd) {
  case SCMD_BUG:
#ifdef IS_BUILDPORT
    filename = BUILDPORT_BUG_FILE;
#else
    filename = BUG_FILE;
#endif
    cmd_name = "bug";
    break;
  case SCMD_TYPO:
#ifdef IS_BUILDPORT
    filename = BUILDPORT_TYPO_FILE;
#else
    filename = TYPO_FILE;
#endif
    cmd_name = "typo";
    break;
  case SCMD_IDEA:
#ifdef IS_BUILDPORT
    filename = BUILDPORT_IDEA_FILE;
#else
    filename = IDEA_FILE;
#endif
    cmd_name = "idea";
    break;
  case SCMD_PRAISE:
#ifdef IS_BUILDPORT
    filename = BUILDPORT_PRAISE_FILE;
#else
    filename = PRAISE_FILE;
#endif
    cmd_name = "praise";
    break;
  default:
    return;
  }

  ct = time(0);
  tmp = asctime(localtime(&ct));

  if (IS_NPC(ch) && !ch->desc) {
    send_to_char("Monsters can't have ideas - Go away.\r\n", ch);
    return;
  }

  skip_spaces(&argument);
  delete_doubledollar(argument);

  if (!*argument) {
    send_to_char("That must be a mistake...\r\n", ch);
    return;
  }

  if (subcmd == SCMD_TYPO) {
    FAILURE_CASE((str_str(argument, "chernobyl") || str_str(argument, "chornobyl")), "Thanks for the report, but we use the Ukrainian spelling of Chornobyl here.");
    FAILURE_CASE((str_str(argument, "produccion")), "Thanks for the report, but Meridional is an Andalusian company, so the Spanish is intended.");
    FAILURE_CASE((str_str(argument, "cetheral")), "Thanks for the report, but cetheral is a Sperethiel word describing a rare pearly, iridescent skin color unique to elves.");
    FAILURE_CASE((str_str(argument, "thru")), "Thanks for the report, but Thru is just an informal, simplified spelling of through. Please clarify further in a follow-up report if the word incidentally contains thru within it.");
    FAILURE_CASE((str_str(argument, "favour")), "Thanks for the report, but Favour is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "favourable")), "Thanks for the report, but Favourable is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "flavour")), "Thanks for the report, but Flavour is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "flavourful")), "Thanks for the report, but Flavourful is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "armour")), "Thanks for the report, but Armour is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "armoured")), "Thanks for the report, but Armoured is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "colour")), "Thanks for the report, but Colour is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "coloured")), "Thanks for the report, but Coloured is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "colourful")), "Thanks for the report, but Colourful is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "colourfully")), "Thanks for the report, but Colourfully is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "honour")), "Thanks for the report, but Honour is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "honourable")), "Thanks for the report, but Honourable is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "honourably")), "Thanks for the report, but Honourably is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "humour")), "Thanks for the report, but Humour is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "humouring")), "Thanks for the report, but Humouring is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "labour")), "Thanks for the report, but Labour is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "labouring")), "Thanks for the report, but Labouring is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "neighbour")), "Thanks for the report, but Neighbour is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "neighbourly")), "Thanks for the report, but Neighbourly is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "neighbouring")), "Thanks for the report, but Neighbouring is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "centre")), "Thanks for the report, but Centre is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "centred")), "Thanks for the report, but Centred is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "metre")), "Thanks for the report, but Metre is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "fibre")), "Thanks for the report, but Fibre is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "theatre")), "Thanks for the report, but Theatre is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "organise")), "Thanks for the report, but Organise is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "organised")), "Thanks for the report, but Organised is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "organising")), "Thanks for the report, but Organising is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "recognise")), "Thanks for the report, but Recognise is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "recognised")), "Thanks for the report, but Recognised is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "recognising")), "Thanks for the report, but Recognising is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "travelled")), "Thanks for the report, but Travelled is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "travelling")), "Thanks for the report, but Travelling is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "cancelled")), "Thanks for the report, but Cancelled is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "cancelling")), "Thanks for the report, but Cancelling is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "modelled")), "Thanks for the report, but Modelled is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "modelling")), "Thanks for the report, but Modelling is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "moreso")), "Thanks for the report, but Moreso is informal American English, not all of us are British.");
    FAILURE_CASE((str_str(argument, "analyse")), "Thanks for the report, but Analyse is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "analysed")), "Thanks for the report, but Analysed is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "analysing")), "Thanks for the report, but Analysing is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "apologise")), "Thanks for the report, but Apologise is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "apologised")), "Thanks for the report, but Apologised is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "apologising")), "Thanks for the report, but Apologise is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "enrol")), "Thanks for the report, but Enrol is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "enrolment")), "Thanks for the report, but Enrolment is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "learnt")), "Thanks for the report, but Learnt is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "spelt")), "Thanks for the report, but Spelt is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "burnt")), "Thanks for the report, but Burnt is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "dreamt")), "Thanks for the report, but Dreamt is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "aluminium")), "Thanks for the report, but Aluminium is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "defence")), "Thanks for the report, but Defence is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "jewellery")), "Thanks for the report, but Jewellery is simply British English, not all of us are Americans.");
    FAILURE_CASE((str_str(argument, "conveyer")), "Thanks for the report, but Conveyer is an acceptable variant spelling of Conveyor.");
    FAILURE_CASE((str_str(argument, "floorplan")), "Thanks for the report, but Floorplan is an informal English compound word.");
  }

  mudlog_vfprintf(ch, LOG_MISCLOG, "%s %s: %s",
                  (ch->desc->original ? GET_CHAR_NAME(ch->desc->original) : GET_CHAR_NAME(ch)),
                  cmd_name,
                  argument);

  if (stat(filename, &fbuf) < 0) {
    perror("Error statting file");
    send_to_char("Okay. Thanks!\r\n", ch);
    return;
  }
  if (fbuf.st_size >= max_filesize) {
    send_to_char("Sorry, the file is full right now.. try again later.\r\n", ch);
    return;
  }
  if (!(fl = fopen(filename, "a"))) {
    perror("do_gen_write");
    send_to_char("Could not open the file.  Sorry.\r\n", ch);
    return;
  }
  fprintf(fl, "%-8s (%6.6s) [%5ld] %s\n", GET_CHAR_NAME(ch), (tmp + 4), GET_ROOM_VNUM(get_ch_in_room(ch)), argument);
  fclose(fl);

#ifdef GITHUB_INTEGRATION
  CURL *curl;
  CURLcode res;

  // If we're running in Windows, this initializes winsock-related things.
  curl_global_init(CURL_GLOBAL_ALL);

  // Get our curl instance.
  curl = curl_easy_init();
  if (curl) {
    char title[100];
    char body[MAX_STRING_LENGTH];
    memset(body, 0, sizeof(body));
    char temp_body[strlen(argument) + 1];
    char labels[256];

    // Select our issue label.
    switch (subcmd) {
      case SCMD_BUG:
        strlcpy(title, "In-Game Bug Report: ", sizeof(title));
        strlcpy(labels, "\"bug\", \"autogenerated\"", sizeof(labels));
        break;
      case SCMD_IDEA:
        strlcpy(title, "In-Game Idea: ", sizeof(title));
        strlcpy(labels, "\"idea\", \"autogenerated\"", sizeof(labels));
        break;
      case SCMD_TYPO:
        strlcpy(title, "In-Game Typo Report: ", sizeof(title));
        strlcpy(labels, "\"typo\", \"autogenerated\"", sizeof(labels));
        break;
      default:
        curl_easy_cleanup(curl);
        curl_global_cleanup();
        return;
    }

    // Compose the issue title and body.
    char *title_ptr = ENDOF(title), *body_ptr = temp_body, *argument_ptr = argument;
    while (*argument_ptr) {
      if (title_ptr - &(title[0]) > 80) {
        // Escape reserved characters.
        if (*argument_ptr == '\\' || *argument_ptr == '"')
          *(body_ptr++) = '\\';
        *(body_ptr++) = *(argument_ptr++);
      } else {
        // Escape reserved characters.
        if (*argument_ptr == '\\' || *argument_ptr == '"')
          *(title_ptr++) = '\\';
        *(title_ptr++) = *(argument_ptr++);
      }
    }
    // Add ellipsis for overflowing titles.
    if (body_ptr != &(temp_body[0])) {
      // We're currently pointing to the uninitialized character directly after the end of the string. Go back one.
      title_ptr--;

      // Track back to discard spaces from title_ptr's end.
      while (isspace(*title_ptr) && title_ptr != &(title[0]))
        title_ptr--;

      // Restore our title pointer to point to the character right after the text.
      title_ptr++;

      // Add the ellipsis to the title.
      for (int i = 0; i < 3; i++)
        *(title_ptr++) = '.';
    }
    // Null-terminate both body and title strings.
    *title_ptr = '\0';
    *body_ptr = '\0';

    // Format the temp body with preceding ellipsis if it exists.
    if (*temp_body) {
      snprintf(body, sizeof(body), "...%s\\r\\n\\r\\n", temp_body);
    }

    // Fill out the character and location details where applicable.
    snprintf(ENDOF(body), sizeof(body) - strlen(body), "Filed by %s (id %ld)", GET_CHAR_NAME(ch), (ch->desc->original ? GET_IDNUM(ch->desc->original) : GET_IDNUM(ch)));
    if (ch->in_room) {
      snprintf(ENDOF(body), sizeof(body) - strlen(body), " from room %ld.", GET_ROOM_VNUM(ch->in_room));
    } else if (ch->in_veh) {
      snprintf(ENDOF(body), sizeof(body) - strlen(body), " from the %s of a vehicle of vnum %ld", ch->vfront ? "front" : "rear", veh_index[ch->in_veh->veh_number].vnum);
      if (ch->in_veh->in_veh) {
        snprintf(ENDOF(body), sizeof(body) - strlen(body), ", located inside another vehicle of vnum %ld.", veh_index[ch->in_veh->in_veh->veh_number].vnum);
      } else if (ch->in_veh->in_room) {
        snprintf(ENDOF(body), sizeof(body) - strlen(body), ", located in room %ld.", GET_ROOM_VNUM(ch->in_veh->in_room));
      } else {
        snprintf(ENDOF(body), sizeof(body) - strlen(body), ".");
      }
    } else {
      snprintf(ENDOF(body), sizeof(body) - strlen(body), ".");
    }

    // Compose our post body.
    char post_body[MAX_STRING_LENGTH];
    snprintf(post_body, sizeof(post_body),
            "{\r\n"
            "  \"title\": \"%s\",\r\n"
            "  \"body\": \"%s\",\r\n"
            "  \"labels\": [\r\n"
            "    %s\r\n"
            "  ]\r\n"
            "}", title, body, labels);
    log(post_body);

    // Set our URL and auth (github_config.cpp)
    curl_easy_setopt(curl, CURLOPT_URL, github_issues_url);
    curl_easy_setopt(curl, CURLOPT_USERPWD, github_authentication);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "AwakeMUD CE GitHub Integration/1.0");

    // Specify our POST data.
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_body);

    // Perform POST request, storing the curl response code.
    res = curl_easy_perform(curl);
    // Check for errors
    if(res != CURLE_OK)
      fprintf(stderr, "curl_easy_perform() failed: %s\r\n", curl_easy_strerror(res));

    // always cleanup
    curl_easy_cleanup(curl);
  }
  curl_global_cleanup();
#endif

  if (subcmd == SCMD_TYPO) {
    // Nudge them to report from the correct room.
    struct room_data *room = get_ch_in_room(ch);
    send_to_char(ch, "Got it-- your typo report has been associated with the room you're standing in (%s^n). If you're reporting a typo for somewhere else, please go there to report it instead.\r\n\r\n", GET_ROOM_NAME(room));

    if (!PLR_FLAGGED(ch, PLR_NO_AUTO_SYSP_AWARDS)) {
      // We reward typos instantly-- they're quick to verify and don't have grey area.
      // All other commands need manual system point awarding from staff. Rationales:
      // - IDEAS: Auto-awarding the idea command would incentivize frivolous ideas that aren't actionable.
      // - BUGS: These often stem from misunderstandings and aren't actually bugs.
      // - PRAISE: Immediate payout would make us question if we were legitimately being given props, or if it was just to get the payout.
      send_to_char("Thanks! You've earned +1 system points for your contribution.\r\n", ch);
      if (GET_TOTAL_SYSTEM_POINTS(ch) < 10) {
        send_to_char("(See ^WHELP SYSPOINTS^n to see what you can do with them.)\r\n", ch);
      }

      gain_syspoints(ch, 1, false, "typo submission");
    } else {
      send_to_char("Thanks! Staff will review this contribution and award system points on the next review cycle.\r\n", ch);
    }
  } else {
    send_to_char("Received, thank you!\r\n", ch);
  }
}

const char *tog_messages[][2] = {
                            {"You should never see this.  Use the \"bug\" command to report!\r\n",
                             "You are AFK.\r\n"},
                            {"Autoexits disabled.\r\n",
                             "Autoexits enabled.\r\n"},
                            {"Compact mode off.\r\n",
                             "Compact mode on.\r\n"},
                            {"You will now have your communication repeated.\r\n",
                             "You will no longer have your communication repeated.\r\n"},
                            {"Fightgag off.\r\n",
                             "Fightgag on.\r\n"},                               // 5
                            {"HolyLight mode off.\r\n",
                             "HolyLight mode on.\r\n"},
                            {"Movegag off.\r\n",
                             "Movegag on.\r\n"},
                            {"You can now hear radio communications.\r\n",
                             "You are now deaf to radio communications.\r\n"},
                            {"Nohassle disabled.\r\n",
                             "Nohassle enabled.\r\n"},                          // 10
                            {"You can now hear the questions channel again.\r\n",
                             "You are now deaf to the questions channel.\r\n"},
                            {"You can now hear shouts.\r\n",
                             "You are now deaf to shouts.\r\n"},
                            {"You can now hear tells.\r\n",
                             "You are now deaf to tells.\r\n"},
                            {"You can now hear the Wiz-channel.\r\n",
                             "You are now deaf to the Wiz-channel.\r\n"},       // 15
                            {"But you are already a pk'er!\r\n",
                             "You're now a pk'er...better watch your back!\r\n"},
                            {"You are no longer on a job.\r\n",
                             "Okay, consider yourself hired!\r\n"},
                            {"You will no longer see the room flags.\r\n",
                             "You will now see the room flags.\r\n"},
                            {"Long exit display disabled.\r\n",
                             "Long exit display enabled.\r\n"},
                            {"Details on rolls disabled.\r\n",
                             "Details on rolls enabled.\r\n"},
                            {"You can now hear the OOC channel.\r\n",
                             "You are now deaf to the OOC channel.\r\n"},
                            {"Auto-invisibility disabled.\r\n",
                             "Auto-invisibility enabled.\r\n"},
                            {"Auto-Assist disabled.\r\n",
                             "Auto-Assist enabled.\r\n"},
                            {"RPE Channel enabled.\r\n",
                             "RPE Channel disabled.\r\n"},
                            {"Hired Channel enabled.\r\n",
                             "Hired Channel disabled.\r\n"},
                            {"Pacify disabled.\r\n",
                             "Pacify enabled.\r\n"},
                            {"You're already Hardcore.\r\n",
                             "Come on baby, don't fear The Reaper...\r\n"},
                            {"You will now see OOC in menus.\r\n",
                             "You will no longer see OOC in menus.\r\n"},
                            {"You will no longer see if people are wielding weapons in room descriptions.\r\n",
                             "You will now see weapons in room descriptions.\r\n"},
                            {"You will no longer display your playergroup affiliation in the wholist.\r\n",
                             "You will now display your playergroup affiliation in the wholist.\r\n"},
                            {"You will no longer receive the keepalive pulses from the MUD.\r\n",
                             "You will now receive keepalive pulses from the MUD.\r\n"},
                            {"Screenreader mode disabled. Your TOGGLE NOCOLOR, TOGGLE NOPROMPT, TOGGLE NOPSEUDOLANGUAGE, and TOGGLE NOTRAFFIC settings have not been altered.\r\n",
                             "Screenreader mode enabled. Extraneous text will be reduced. Color, prompts, pseudolanguage strings, and traffic ambiance messages have been disabled for you, you may TOGGLE NOCOLOR, TOGGLE NOPROMPT, TOGGLE NOPSEUDOLANGUAGE, and TOGGLE NOTRAFFIC respectively to restore them.\r\n"},
                            {"You will now receive ANSI color codes again.\r\n",
                             "You will no longer receive ANSI color codes.\r\n"},
                            {"You will now receive prompts.\r\n",
                             "You will no longer receive prompts automatically.\r\n"},
                            {"You will now continue attacking downed NPCs.\r\n",
                             "You will no longer autokill NPCs, and will instead stop when they're downed.\r\n"},
                            {"You will now see names auto-appended to voices.\r\n",
                             "You will no longer see names auto-appended to voices.\r\n"},
                            {"You will see room descriptions when moving.\r\n",
                             "You will no longer see room descriptions when moving.\r\n"},
                            {"You will now see text highlights from characters.\r\n",
                             "You will no longer see text highlights from characters.\r\n"},
                            {"You will now see pseudolanguage strings.\r\n",
                             "You will no longer see pseudolanguage strings.\r\n"},
                            {"You will now see the idle nuyen reward messages.\r\n",
                             "You will no longer see the idle nuyen reward messages.\r\n"},
                            {"Player cyberdocs are no longer able to operate on you.\r\n",
                             "Player cyberdocs are now able to operate on you. This flag will be un-set after each operation.\r\n"},
                            {"You will return to the void when idle.\r\n",
                             "You will no longer void on idle out. This means you are vulnerable, you have been warned.\r\n"},
                            {"You un-squelch your staff radio powers: You no longer require a radio to hear broadcasts, and will hear any language.\r\n",
                             "You squelch your staff radio listening powers: You now require a radio, and your language skills are suppressed.\r\n"},
                            {"You will now show up by name on the where-list.\r\n",
                             "You will no longer show up by name on the where-list.\r\n"},
                            {"You will no longer see newbie tips.\r\n",
                             "You will now see newbie tips.\r\n"},
                            {"You will no longer automatically stand when knocked down.\r\n",
                             "You will now automatically stand when knocked down.\r\n"},
                            {"You will no longer automatically attempt to kip-up when knocked down.\r\n",
                             "You will now automatically attempt to kip-up when knocked down.\r\n"},
                            {"You will now see weather and lighting messages in rooms.\r\n",
                             "You will no longer see weather and lighting messages in rooms.\r\n"},
                            {"You will now receive XTERM256 colors.\r\n",
                             "You will no longer receive XTERM256 colors. All colors will be coerced to ANSI.\r\n"},
                            {"ANSI colors will no longer be enforced. You'll see the MUD in the intended colors.\r\n",
                             "You can now configure ANSI colors in your client.\r\n"},
                            {"Your modulator will now send alerts to all player doctors when you are mortally wounded.\r\n",
                             "Your modulator will no longer send alerts to all player doctors when you go down.\r\n"},
                            {"You can now be followed again.\r\n",
                             "OK, player characters are unable to follow you until you ^WTOGGLE NOFOLLOW^n again. You can lose existing followers with ^WUNFOLLOW X^n.\r\n"},
                            {"You will now see your prompt displayed when you change it.\r\n",
                             "OK, your prompt will no longer display when you change it.\r\n"},
                            {"You will now participate in combat again.\r\n",
                             "OK, you will no longer be able to initiate combat or fight back.\r\n"},
                            {"You will now see ambiance messages and environmental echoes about traffic.\r\n",
                             "You will no longer see ambiance messages and environmental echoes about traffic.\r\n"},
                            {"You will now automatically ready your holstered/sheathed weapons.\r\n",
                             "You will no longer automatically ready your holstered/sheathed weapons.\r\n"},
                            {"You will now see roundtime messages for your actions.\r\n",
                             "You will no longer see roundtime messages for your actions.\r\n"},
                            {"You will now see DocWagon alerts from other players' receivers.\r\n",
                             "You will no longer see DocWagon alerts from other players' receivers.\r\n",},
                            {"Your gear will now be hidden when concealment checks are not passed.\r\n",
                             "Your gear will now always show even when concealment checks would pass.\r\n"}
                          };

ACMD(do_toggle)
{
  long result = 0;
  int mode = 0;

  if (IS_NPC(ch)) {
    send_to_char("You cannot view or change your preferences in your current form.\r\n", ch);
    return;
  }
  skip_spaces(&argument);
  if (!*argument) {
    // Wipe out our string.
    strlcpy(buf, "", sizeof(buf));

      int printed = 0;
    for (int i = 0; i < PRF_MAX; i++) {
      // Skip the unused holes in our preferences.
/*    if (i == PRF_UNUSED2_PLS_REPLACE) {
        continue;
      }*/

      // Skip the things that morts should not see.
      if (!IS_SENATOR(ch) && preference_bits_v2[i].staff_only) {
        continue;
      }

      // Skip log bits.
      if ((i >= PRF_CONNLOG && i <= PRF_ZONELOG) || i == PRF_CHEATLOG || i == PRF_BANLOG || i == PRF_GRIDLOG || i == PRF_WRECKLOG
          || i == PRF_PGROUPLOG || i == PRF_HELPLOG || i == PRF_PURGELOG || i == PRF_FUCKUPLOG || i == PRF_ECONLOG || i == PRF_RADLOG
          || i == PRF_IGNORELOG || i == PRF_MAILLOG)
        continue;

      // Skip pgroup tag pref for non-grouped.
      if (i == PRF_SHOWGROUPTAG && (!GET_PGROUP_MEMBER_DATA(ch) || !GET_PGROUP(ch)))
        continue;

      // Skip rolls if you can't use it.
      if (i == PRF_ROLLS && !(IS_SENATOR(ch) || _OVERRIDE_ALLOW_PLAYERS_TO_USE_ROLLS_ || PLR_FLAGGED(ch, PLR_PAID_FOR_ROLLS)))
        continue;

      // Select ONOFF or YESNO display type based on field 2.
      if (preference_bits_v2[i].on_off) {
        strlcpy(buf2, ONOFF(PRF_FLAGGED(ch, i)), sizeof(buf2));
      } else {
        strlcpy(buf2, YESNO(PRF_FLAGGED(ch, i)), sizeof(buf2));
      }

      // Compose and append our line.
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf),
              "%30s: ^%c%-3s%s^n",
              preference_bits_v2[i].name,
              PRF_FLAGGED(ch, i) ? 'g' : 'n',
              buf2,
              printed%2 == 1 || PRF_FLAGGED(ch, PRF_SCREENREADER) ? "\r\n" : "");

      // Increment our spacer.
      printed++;

    }

    // Calculate and add the wimpy level.
    if (GET_WIMP_LEV(ch) == 0) {
      strlcpy(buf2, "OFF", sizeof(buf2));
    } else {
      snprintf(buf2, sizeof(buf2), "%-3d", GET_WIMP_LEV(ch));
    }
    snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "%s%18s: %-3s",
      printed%3 == 0 ? "\r\n" : "",
      "Wimpy",
      buf2
    );
    send_to_char(buf, ch);
  } else {
    if (!PLR_FLAGGED(ch, PLR_ENABLED_DRUGS) && !str_cmp(argument, "druguse")) {
      send_to_char("You have permanently enabled drug usage. Enjoy!\r\n", ch);
      PLR_FLAGS(ch).SetBit(PLR_ENABLED_DRUGS);
      return;
    }

    if (is_abbrev(argument, "afk"))
      result = PRF_TOG_CHK(ch, PRF_AFK);
    else if (is_abbrev(argument, "autoexits")) {
      result = PRF_TOG_CHK(ch, PRF_AUTOEXIT);
      mode = 1;
    } else if (is_abbrev(argument, "compact")) {
      result = PRF_TOG_CHK(ch, PRF_COMPACT);
      mode = 2;
    } else if (is_abbrev(argument, "echo") || is_abbrev(argument, "repeat") || is_abbrev(argument, "norepeat")) {
      result = PRF_TOG_CHK(ch, PRF_NOREPEAT);
      mode = 3;
    } else if (is_abbrev(argument, "fightgag")) {
      result = PRF_TOG_CHK(ch, PRF_FIGHTGAG);
      mode = 4;
    } else if (is_abbrev(argument, "holylight") && IS_SENATOR(ch)) {
      result = PRF_TOG_CHK(ch, PRF_HOLYLIGHT);
      mode = 5;
    } else if (is_abbrev(argument, "movegag")) {
      result = PRF_TOG_CHK(ch, PRF_MOVEGAG);
      mode = 6;
    } else if ((is_abbrev(argument, "noradio") || is_abbrev(argument, "radio")) && IS_SENATOR(ch)) {
      result = PRF_TOG_CHK(ch, PRF_NORADIO);
      mode = 7;
    } else if (is_abbrev(argument, "nohassle") && IS_SENATOR(ch)) {
      result = PRF_TOG_CHK(ch, PRF_NOHASSLE);
      mode = 8;
    } else if (is_abbrev(argument, "nonewbie") || is_abbrev(argument, "newbie") || is_abbrev(argument, "questions") || is_abbrev(argument, "noquestions")) {
      result = PRF_TOG_CHK(ch, PRF_NOQUESTIONS);
      mode = 9;
    } else if (is_abbrev(argument, "noshout") || is_abbrev(argument, "shout") || is_abbrev(argument, "deaf")) {
      result = PRF_TOG_CHK(ch, PRF_DEAF);
      mode = 10;
    } else if ((is_abbrev(argument, "notell") || is_abbrev(argument, "tell"))) {
      result = PRF_TOG_CHK(ch, PRF_NOTELL);
      mode = 11;
    } else if (is_abbrev(argument, "ooc") || is_abbrev(argument, "noooc")) {
      result = PRF_TOG_CHK(ch, PRF_NOOOC);
      mode = 18;
    } else if (is_abbrev(argument, "menugag")) {
      result = PRF_TOG_CHK(ch, PRF_MENUGAG);
      mode = 25;
    } else if (is_abbrev(argument, "pk")) {
#ifndef ENABLE_PK
      send_to_char("Sorry, the PK system has been disabled.\r\n", ch);
      return;
#endif
      if (PLR_FLAGGED(ch, PLR_NEWBIE)) {
        send_to_char("You are not yet able to become a pk'er.\r\n", ch);
        return;
      }
      if (PRF_FLAGGED(ch, PRF_PKER)) {
        send_to_char("You are already a pk'er!\r\n", ch);
        return;
      }
      if (!PRF_FLAGGED(ch, PRF_PKER))
        PRF_FLAGS(ch).SetBit(PRF_PKER);
      mode = 13;
      result = 1;
    } else if (is_abbrev(argument, "hired") || is_abbrev(argument, "quest")) {
      result = PRF_TOG_CHK(ch, PRF_HIRED);
      mode = 14;
    } else if (is_abbrev(argument, "rolls") && (IS_SENATOR(ch) || _OVERRIDE_ALLOW_PLAYERS_TO_USE_ROLLS_ || PLR_FLAGGED(ch, PLR_PAID_FOR_ROLLS))) {
      result = PRF_TOG_CHK(ch, PRF_ROLLS);
      mode = 17;
    } else if (is_abbrev(argument, "roomflags") && IS_SENATOR(ch)) {
      result = PRF_TOG_CHK(ch, PRF_ROOMFLAGS);
      mode = 15;
    } else if (is_abbrev(argument, "longexits")) {
      result = PRF_TOG_CHK(ch, PRF_LONGEXITS);
      mode = 16;
    } else if (is_abbrev(argument, "autoinvis")) {
      result = PRF_TOG_CHK(ch, PRF_AUTOINVIS);
      mode = 19;
    } else if (is_abbrev(argument, "assist") || is_abbrev(argument, "autoassist")) {
      result = PRF_TOG_CHK(ch, PRF_ASSIST);
      mode = 20;
    } else if (is_abbrev(argument, "norpe") || is_abbrev(argument, "rpe")) {
      result = PRF_TOG_CHK(ch, PRF_NORPE);
      mode = 21;
    } else if (is_abbrev(argument, "nohired")) {
      result = PRF_TOG_CHK(ch, PRF_NOHIRED);
      mode = 22;
    } else if (is_abbrev(argument, "pacify") && IS_SENATOR(ch)) {
      result = PRF_TOG_CHK(ch, PRF_PACIFY);
      if (ch->in_room) {
        if (result)
          ch->in_room->peaceful++;
        else
          ch->in_room->peaceful--;
      }
      mode = 23;
   } else if (is_abbrev(argument, "longweapon")) {
      result = PRF_TOG_CHK(ch, PRF_LONGWEAPON);
      mode = 26;
    } else if (is_abbrev(argument, "hardcore")) {
      if (!PLR_FLAGGED(ch, PLR_NOT_YET_AUTHED)) {
        send_to_char("It's too late for you to toggle Hardcore Mode.\r\n", ch);
        return;
      }
      if (GET_LEVEL(ch) > 1) {
        send_to_char("Being an Immortal is Hardcore enough.\r\n", ch);
        return;
      }
      if (!PRF_FLAGGED(ch, PRF_HARDCORE)) {
        turn_hardcore_on_for_character(ch);
      }
      mode = 24;
      result = 1;
    } else if (is_abbrev(argument, "showpgtags") || is_abbrev(argument, "showgrouptags") || is_abbrev(argument, "showtags")) {
      result = PRF_TOG_CHK(ch, PRF_SHOWGROUPTAG);
      mode = 27;
    } else if (is_abbrev(argument, "keepalives")) {
      result = PRF_TOG_CHK(ch, PRF_KEEPALIVE);
      mode = 28;
    } else if (is_abbrev(argument, "screenreader")) {
      result = PRF_TOG_CHK(ch, PRF_SCREENREADER);

      // Turning on the screenreader? Color and prompt goes off.
      if (result) {
        PRF_FLAGS(ch).SetBit(PRF_NOCOLOR);
        PRF_FLAGS(ch).SetBit(PRF_NOPROMPT);
        PRF_FLAGS(ch).SetBit(PRF_NOPSEUDOLANGUAGE);
        PRF_FLAGS(ch).SetBit(PRF_NOTRAFFIC);
      }
      mode = 29;
    } else if (is_abbrev(argument, "nocolors") || is_abbrev(argument, "colors") || is_abbrev(argument, "colours")) {
      result = PRF_TOG_CHK(ch, PRF_NOCOLOR);
      mode = 30;
    } else if (is_abbrev(argument, "noprompts") || is_abbrev(argument, "prompts")) {
      result = PRF_TOG_CHK(ch, PRF_NOPROMPT);
      mode = 31;
    } else if (is_abbrev(argument, "autokill") || is_abbrev(argument, "noautokill")) {
      result = PRF_TOG_CHK(ch, PRF_NOAUTOKILL);
      mode = 32;
    } else if (is_abbrev(argument, "radionames") || is_abbrev(argument, "voicenames") || is_abbrev(argument, "voice names")) {
      result = PRF_TOG_CHK(ch, PRF_NO_RADIO_NAMES);
      mode = 33;
    } else if (is_abbrev(argument, "brief") || is_abbrev(argument, "roomdescs")) {
      result = PRF_TOG_CHK(ch, PRF_BRIEF);
      mode = 34;
    } else if (is_abbrev(argument, "highlights") || is_abbrev(argument, "nohighlights")) {
      result = PRF_TOG_CHK(ch, PRF_NOHIGHLIGHT);
      mode = 35;
    } else if (is_abbrev(argument, "pseudolanguage") || is_abbrev(argument, "nopseudolanguage")) {
      result = PRF_TOG_CHK(ch, PRF_NOPSEUDOLANGUAGE);
      mode = 36;
    } else if (is_abbrev(argument, "noidlenuyenmessage") || is_abbrev(argument, "no idle nuyen message")) {
      result = PRF_TOG_CHK(ch, PRF_NO_IDLE_NUYEN_REWARD_MESSAGE);
      mode = 37;
    } else if (is_abbrev(argument, "cyberdoc")) {
      result = PRF_TOG_CHK(ch, PRF_TOUCH_ME_DADDY);
      mode = 38;
    } else if (is_abbrev(argument, "voiding") || is_abbrev(argument, "no void on idle")) {
      result = PRF_TOG_CHK(ch, PRF_NO_VOID_ON_IDLE);
      mode = 39;
    } else if (IS_SENATOR(ch) && (is_abbrev(argument, "staffradio") || is_abbrev(argument, "suppress staff radio"))) {
      result = PRF_TOG_CHK(ch, PRF_SUPPRESS_STAFF_RADIO);
      mode = 40;
    } else if (is_abbrev(argument, "nowhere") || is_abbrev(argument, "where") || is_abbrev(argument, "anonymous on where")) {
      result = PRF_TOG_CHK(ch, PRF_ANONYMOUS_ON_WHERE);
      mode = 41;
    } else if (is_abbrev(argument, "tips") || is_abbrev(argument, "sees newbie tips") || is_abbrev(argument, "hints")) {
      result = PRF_TOG_CHK(ch, PRF_SEE_TIPS);
      mode = 42;
    } else if (is_abbrev(argument, "autostand") || is_abbrev(argument, "stand")) {
      result = PRF_TOG_CHK(ch, PRF_AUTOSTAND);
      mode = 43;
    } else if (is_abbrev(argument, "autokipup") || is_abbrev(argument, "kipup") || is_abbrev(argument, "autokip-up") || is_abbrev(argument, "kip-up")) {
      if (!PLR_FLAGGED(ch, PLR_PAID_FOR_KIPUP)) {
        send_to_char("You don't know how to kip up.\r\n", ch);
        return;
      }
      result = PRF_TOG_CHK(ch, PRF_AUTOKIPUP);
      mode = 44;
    } else if (is_abbrev(argument, "weather") || is_abbrev(argument, "rain") || is_abbrev(argument, "noweather") || is_abbrev(argument, "no weather")) {
      result = PRF_TOG_CHK(ch, PRF_NO_WEATHER);
      mode = 45;
    } else if (is_abbrev(argument, "xterm256") || is_abbrev(argument, "xterm-256") || is_abbrev(argument, "no xterm-256 color") || is_abbrev(argument, "!xterm256")) {
      result = PRF_TOG_CHK(ch, PRF_DISABLE_XTERM);
      mode = 46;
      if (result) {
        disable_xterm_256(ch->desc);
      } else {
        enable_xterm_256(ch->desc);
      }
    } else if (is_abbrev(argument, "client-configurable colors") || is_abbrev(argument, "coerce ansi") || is_abbrev(argument, "color coercion")) {
      result = PRF_TOG_CHK(ch, PRF_COERCE_ANSI);
      mode = 47;
      if (result) {
        if (ch->desc->pProtocol)
          ch->desc->pProtocol->do_coerce_ansi_capable_colors_to_ansi = TRUE;
      } else {
        if (ch->desc->pProtocol)
          ch->desc->pProtocol->do_coerce_ansi_capable_colors_to_ansi = FALSE;
      }
    } else if (is_abbrev(argument, "alert doctors on mort") || is_abbrev(argument, "don't alert doctors on mort") || is_abbrev(argument, "doctors") || is_abbrev(argument, "docwagon")) {
      result = PRF_TOG_CHK(ch, PRF_DONT_ALERT_PLAYER_DOCTORS_ON_MORT);
      mode = 48;
    } else if (is_abbrev(argument, "nofollow") || is_abbrev(argument, "follow") || is_abbrev(argument, "no follow")) {
      result = PRF_TOG_CHK(ch, PRF_NOFOLLOW);
      mode = 49;
    } else if (is_abbrev(argument, "change message")) {
      result = PRF_TOG_CHK(ch, PRF_SUPPRESS_PROMPT_CHANGE);
      mode = 50;
    } else if (is_abbrev(argument, "passive combat")) {
      result = PRF_TOG_CHK(ch, PRF_PASSIVE_IN_COMBAT);
      mode = 51;
    } else if (is_abbrev(argument, "traffic") || is_abbrev(argument, "notraffic") || is_abbrev(argument, "no traffic")) {
      result = PRF_TOG_CHK(ch, PRF_NOTRAFFIC);
      mode = 52;
    } else if (is_abbrev(argument, "autoready") || is_abbrev(argument, "ready") || is_abbrev(argument, "no autoready") || is_abbrev(argument, "no ready")) {
      result = PRF_TOG_CHK(ch, PRF_NO_AUTOREADY);
      mode = 53;
    } else if (is_abbrev(argument, "roundtime messages") || is_abbrev(argument, "no roundtime messages") || is_abbrev(argument, "round time messages") || is_abbrev(argument, "no round time messages")) {
      result = PRF_TOG_CHK(ch, PRF_NOROUNDTIME);
      mode = 54;
    } else if (is_abbrev(argument, "mute docwagon alerts")) {
      result = PRF_TOG_CHK(ch, PRF_MUTE_DOCWAGON_ALERTS);
      mode = 55;
    } else if (is_abbrev(argument, "show covered gear") || is_abbrev(argument, "covered gear")) {
      result = PRF_TOG_CHK(ch, PRF_REVEALED);
      mode = 56;
    } else if (is_abbrev(argument, "alphabetize parts") || is_abbrev(argument, "alphabetize programs") || is_abbrev(argument, "alphabetize deckbuilding")) {
      // don't @ me about using a PLR flag for a PRF, it's just really convenient because it's already set to 1 for everyone who exists.
      if (PLR_FLAGGED(ch, PLR_DEALPHABETIZE_DECKBUILDING)) {
        send_to_char(ch, "OK, you will now see alphabetized lists of parts and programs during deck creation.\r\n");
        PLR_FLAGS(ch).RemoveBit(PLR_DEALPHABETIZE_DECKBUILDING);
      } else {
        send_to_char(ch, "You have been restored to the old-style interface of internal index numbers for parts and software during deck creation.\r\n");
        PLR_FLAGS(ch).SetBit(PLR_DEALPHABETIZE_DECKBUILDING);
      }
      SaveChar(ch);
      return;
    } else {
      send_to_char("That is not a valid toggle option.\r\n", ch);
      return;
    }
    if (result)
      send_to_char(tog_messages[mode][1], ch);
    else
      send_to_char(tog_messages[mode][0], ch);
  }

  SaveChar(ch);
}

ACMD(do_brief) {
  char scratch[] = { "brief" };
  do_toggle(ch, scratch, 0, 0);
}

ACMD(do_slowns)
{
  extern int nameserver_is_slow;
  int result = (nameserver_is_slow = !nameserver_is_slow);

  if (result)
    send_to_char("Nameserver_is_slow changed to YES; sitenames will no longer be resolved.\r\n", ch);
  else
    send_to_char("Nameserver_is_slow changed to NO; IP addresses will now be resolved.\r\n", ch);
}

#define _SKILL_MODE_GENERAL 0
#define _SKILL_MODE_COMBAT 1
#define _SKILL_MODE_SOCIAL 2
#define _SKILL_MODE_VEHICLE_RELATED 3
#define _SKILL_MODE_DECKING 4
#define _SKILL_MODE_MAGICAL 5
#define _SKILL_MODE_LANGUAGES 6
#define _SKILL_MODE_NERPS 7
#define _SKILL_MODE_OTAKU 8
#define _NUM_SKILL_MODES 9

const char *_skill_modes[] = {
  "general skills",
  "combat skills",
  "social skills",
  "vehicle-related skills",
  "decking skills",
  "magical skills",
  "languages",
  "non-implemented (NERP) skills",
  "otaku skills"
};

void _send_alphabetized_skills_to_ch(struct char_data *ch, const char *arg, int mode) {
  std::vector<std::string> vec;

  // Pull all their skills into a vector. This function catgeorizes them for better display.
  for (int i = MIN_SKILLS; i < MAX_SKILLS; i++) {
    switch (mode) {
      case _SKILL_MODE_GENERAL:
        if (SKILL_IS_LANGUAGE(i) || SKILL_IS_VEHICLE_RELATED(i) || SKILL_IS_DECKING(i) || SKILL_IS_MAGICAL(i) || SKILL_IS_NERPS(i) || SKILL_IS_COMBAT(i) || SKILL_IS_SOCIAL(i) || SKILL_IS_OTAKU(i))
          continue;
        break;
      case _SKILL_MODE_VEHICLE_RELATED:
        if (!SKILL_IS_VEHICLE_RELATED(i))
          continue;
        break;
      case _SKILL_MODE_COMBAT:
        if (!SKILL_IS_COMBAT(i))
          continue;
        break;
      case _SKILL_MODE_DECKING:
        if (!SKILL_IS_DECKING(i))
          continue;
        break;
      case _SKILL_MODE_MAGICAL:
        if (!SKILL_IS_MAGICAL(i))
          continue;
        break;
      case _SKILL_MODE_LANGUAGES:
        if (!SKILL_IS_LANGUAGE(i))
          continue;
        break;
      case _SKILL_MODE_NERPS:
        if (!SKILL_IS_NERPS(i))
          continue;
        break;
      case _SKILL_MODE_SOCIAL:
        if (!SKILL_IS_SOCIAL(i))
          continue;
        break;
      case _SKILL_MODE_OTAKU:
        if (!SKILL_IS_OTAKU(i))
          continue;
        break;
    }

    if (*arg && !is_abbrev(arg, skills[i].name))
      continue;

    if ((GET_SKILL(ch, i)) > 0) {
      snprintf(buf2, sizeof(buf2), "%-40s %s\r\n", skills[i].name,
               how_good(i, GET_SKILL(ch, i), GET_CHIPJACKED_SKILL(ch, i), GET_RAW_SKILL(ch, i))
              );
      vec.push_back(std::string(buf2));
    }
  }

  // Only print if they have skills in this category.
  if (!vec.empty()) {
    std::sort(vec.begin(), vec.end());

    if (*arg) {
      send_to_char(ch, "%sYou know the following ^c%s^n that start with '%s':\r\n", mode ? "\r\n" : "", _skill_modes[mode], arg);
    } else {
      send_to_char(ch, "%sYou know the following ^c%s^n:\r\n", mode ? "\r\n" : "", _skill_modes[mode]);
    }

    for (auto str : vec) {
      send_to_char(STRING_TO_CSTR(str), ch);
    }
  }
}

/* Assumes that *argument does start with first letter of chopped string */
ACMD(do_skills)
{
  one_argument(argument, arg);

  if (subcmd == SCMD_SKILLS) {
    // Send skills from each mode.
    for (int mode_idx = 0; mode_idx < _NUM_SKILL_MODES; mode_idx++) {
      _send_alphabetized_skills_to_ch(ch, arg, mode_idx);
    }
  } else if (subcmd == SCMD_ABILITIES) {
    if (*arg) {
      send_to_char(ch, "You know the following abilities that start with '%s':\r\n", arg);
    } else {
      send_to_char(ch, "You know the following abilities:\r\n");
    }
    
    render_targets_abilities_to_viewer(ch, ch);
  } else {
    mudlog_vfprintf(ch, LOG_SYSLOG, "SYSERR: Unknown subcmd %d to do_skills!", subcmd);
  }
}

ACMD(do_reload)
{
  struct obj_data *i, *gun = NULL, *m = NULL, *ammo = NULL; /* Appears unused:  *bin = NULL; */
  int n, mount = 0;
  struct veh_data *veh = NULL;
  int ammotype = -1;

  const char *ammo_type_ptr = NULL;

  argument = two_arguments(argument, buf, buf1);

  // Disqualifying condition: If you're in combat and wielding an assault cannon, you don't get to reload it. (TODO: what stops someone from unwield, reload, wield?)
  if (CH_IN_COMBAT(ch) && GET_EQ(ch, WEAR_WIELD) && GET_WEAPON_SKILL(GET_EQ(ch, WEAR_WIELD)) == SKILL_ASSAULT_CANNON) {
    send_to_char("You can't combat-reload an assault cannon while wielding it! You'll need to ^WUNWIELD^n, ^WRELOAD^n, and ^WWIELD^n it again.\r\n", ch);
    return;
  }

  {
    // In-vehicle reloading with mounts.
    if (ch->in_veh) {
      // In-vehicle mounted-weapon reloading via 'reload mount [x]'
      if (is_abbrev(buf, "mount")) {
        veh = ch->in_veh;
        mount = atoi(buf1);

        if (!isdigit(*buf1)) {
          ammo_type_ptr = buf1;
        } else {
          ammo_type_ptr = argument;
        }

        for (m = veh->mount; m; m = m->next_content)
          if (--mount < 0)
            break;

        if (!m) {
          send_to_char("There aren't that many mounts in your vehicle.\r\n", ch);
          return;
        }
      }

      // No argument and manning? Reload the turret with what's already in it.
      else if (!*buf && (m = get_mount_manned_by_ch(ch))) {
        veh = ch->in_veh;
        ammo_type_ptr = NULL;
      }
    }

    // Mounted weapon reloading via 'reload <vehicle> [x]'
    else if (*buf && (veh = get_veh_list(buf, ch->in_veh ? ch->in_veh->carriedvehs : ch->in_room->vehicles, ch))) {
      if (veh->type != VEH_DRONE) {
        send_to_char("You have to be inside a vehicle to reload the mounts.\r\n", ch);
        return;
      }
      mount = atoi(buf1);

      if (!isdigit(*buf1)) {
        ammo_type_ptr = buf1;
      } else {
        ammo_type_ptr = argument;
      }

      for (m = veh->mount; m; m = m->next_content)
        if (--mount < 0)
          break;

      if (!m) {
        send_to_char(ch, "There aren't that many mounts on %s.\r\n", GET_VEH_NAME(veh));
        return;
      }
    }

    // Process mount reloading.
    if (veh && m) {
      // Iterate over the mount and look for its weapon and ammo box.
      if (!(gun = get_mount_weapon(m))) {
        send_to_char(ch, "There is no weapon attached to %s.\r\n", decapitalize_a_an(GET_OBJ_NAME(m)));
        return;
      }

      if (GET_WEAPON_MAX_AMMO(gun) <= 0) {
        send_to_char(ch, "%s has an internal ammo supply that doesn't need reloading.\r\n", capitalize(GET_OBJ_NAME(gun)));
        return;
      }

      ammo = get_mount_ammo(m);

      int weapontype = GET_WEAPON_ATTACK_TYPE(gun);
      ammotype = ammo ? GET_AMMOBOX_TYPE(ammo) : AMMO_NORMAL;
      int max = GET_WEAPON_MAX_AMMO(gun) * MOUNTED_GUN_AMMO_CAPACITY_MULTIPLIER;

      FAILURE_CASE(ammo && GET_AMMOBOX_TYPE(ammo) == AMMO_AV, "You can't reload weapons that contain AV ammo.");

      if (ammo_type_ptr && *ammo_type_ptr) {
        for (int i = NUM_AMMOTYPES - 1; i >= AMMO_NORMAL ; i--) {
          if (str_str(ammo_type[i].name, ammo_type_ptr)) {
            ammotype = i;
            break;
          }
        }
      }

      int pocket_quantity = GET_BULLETPANTS_AMMO_AMOUNT(ch, weapontype, ammotype);
      if (pocket_quantity <= 0) {
        send_to_char(ch, "You don't have any %s in your pockets.\r\n", get_ammo_representation(weapontype, ammotype, 0, ch));
        return;
      }

      // If the mount already has an ammo box, fill it.
      if (ammo) {
        // Replace an existing box (fall through to the below code)
        if (GET_AMMOBOX_TYPE(ammo) != ammotype && GET_AMMOBOX_QUANTITY(ammo) > 0) {
          if (GET_IDNUM(ch) != veh->owner && veh->locked) {
            send_to_char("The ammo bin is locked-- you can't swap out ammo types.\r\n", ch);
            return;
          }

          send_to_char("You swap out the existing ammo bin with a new one.\r\n", ch);
          obj_from_obj(ammo);
          obj_to_char(ammo, ch);

          if (gun->contains && GET_OBJ_TYPE(gun->contains) == ITEM_GUN_MAGAZINE) {
            struct obj_data *magazine = gun->contains;
            update_bulletpants_ammo_quantity(ch, GET_MAGAZINE_BONDED_ATTACKTYPE(magazine), GET_MAGAZINE_AMMO_TYPE(magazine), GET_MAGAZINE_AMMO_COUNT(magazine));
            obj_from_obj(magazine);
            extract_obj(magazine);
          }
        }
        // Refill existing box, then bail out
        else {
          if (pocket_quantity > 0) {
            if ((max -= GET_AMMOBOX_QUANTITY(ammo)) < 1) {
              send_to_char(ch, "The ammunition bin on %s is already full.\r\n", decapitalize_a_an(GET_OBJ_NAME(m)));
            } else {
              max = MIN(max, pocket_quantity);
              update_ammobox_ammo_quantity(ammo, max, "bin-reloading pt 1", veh);
              GET_AMMOBOX_TYPE(ammo) = ammotype;
              update_bulletpants_ammo_quantity(ch, weapontype, ammotype, -max);
              send_to_char(ch, "You insert %d %s into %s.\r\n",
                           max,
                           get_ammo_representation(weapontype, ammotype, max, ch),
                           decapitalize_a_an(GET_OBJ_NAME(m)));
            }
          } else {
            send_to_char(ch, "You don't have any %s in your pockets.\r\n", get_ammo_representation(weapontype, ammotype, 0, ch));
          }
          return;
        }
      }

      // No ammo box found-- make a new one.
      max = MIN(max, pocket_quantity);
      ammo = read_object(OBJ_BLANK_AMMOBOX, VIRTUAL, OBJ_LOAD_REASON_MOUNT_BIN_RELOAD);
      GET_AMMOBOX_WEAPON(ammo) = weapontype;
      GET_AMMOBOX_TYPE(ammo) = ammotype;
      GET_AMMOBOX_QUANTITY(ammo) = 0;
      update_ammobox_ammo_quantity(ammo, max, "bin-reloading pt 2", veh);
      update_bulletpants_ammo_quantity(ch, weapontype, ammotype, -max);
      ammo->restring = str_dup(get_ammobox_default_restring(ammo));
      obj_to_obj(ammo, m);
      send_to_char(ch, "You insert %d %s into %s.\r\n",
                   max,
                   get_ammo_representation(weapontype, ammotype, max, ch),
                   decapitalize_a_an(GET_OBJ_NAME(m)));
      return;


    } /* End of mount evaluation. */
  } /* end of mounts */

  // Compare their argument with ammo types.
  if (*buf) {
    for (int i = NUM_AMMOTYPES - 1; i >= AMMO_NORMAL ; i--) {
      if (str_str(ammo_type[i].name, buf)) {
        ammotype = i;
        *buf = '\0';
        break;
      }
    }
  }

  // Reload with no argument.
  if (!*buf) {
    // Check wielded weapon.
    if (is_reloadable_weapon(GET_EQ(ch, WEAR_WIELD), ammotype))
      gun = GET_EQ(ch, WEAR_WIELD);

    // Check held weapon.
    else if (is_reloadable_weapon(GET_EQ(ch, WEAR_HOLD), ammotype))
      gun = GET_EQ(ch, WEAR_HOLD);

    // Start scanning.
    else {
      // Scan equipped items, excluding light.
      for (n = 0; n < (NUM_WEARS - 1) && !gun; n++)
        if (is_reloadable_weapon(GET_EQ(ch, n), ammotype))
          gun = GET_EQ(ch, n);

      // Scan carried items.
      for (i = ch->carrying; i && !gun; i = i->next_content)
        if (is_reloadable_weapon(i, ammotype))
          gun = i;
    }

    if (!gun) {
      send_to_char("No weapons in need of reloading found.\r\n", ch);
      return;
    }
    // def = 1;
  }

  else if (!(gun = get_object_in_equip_vis(ch, buf, ch->equipment, &n)))
    if (!(gun = get_obj_in_list_vis(ch, buf, ch->carrying))) {
      send_to_char(ch, "You don't have a '%s'.\r\n", buf);
      return;
    }

  if (GET_OBJ_TYPE(gun) != ITEM_WEAPON
      || !WEAPON_IS_GUN(gun)
      || GET_WEAPON_MAX_AMMO(gun) <= 0)
  {
    send_to_char(ch, "%s is not a reloadable weapon!\r\n", capitalize(GET_OBJ_NAME(gun)));
    return;
  }

  // At this point, we know we have a reloadable weapon. All we have to do is parse out the ammotype.

  // No ammotype? Reload with whatever's in it (normal if nothing).
  if (!*buf1) {
    reload_weapon_from_bulletpants(ch, gun, ammotype);
    return;
  }

  // Compare their buf1 against the valid ammo types.
  for (int am = NUM_AMMOTYPES - 1; am >= AMMO_NORMAL ; am--) {
    if (str_str(ammo_type[am].name, buf1)) {
      ammotype = am;
      break;
    }
  }

  // They entered something, but it wasn't kosher.
  if (ammotype == -1) {
    send_to_char(ch, "'%s' is not a recognized ammo type. Valid types are: ", buf1);
    bool is_first = TRUE;
    for (int am = AMMO_NORMAL; am < NUM_AMMOTYPES; am++) {
      send_to_char(ch, "%s%s", is_first ? "" : ", ", ammo_type[am].name);
      is_first = FALSE;
    }
    send_to_char(".\r\n", ch);
    return;
  }

  // Good to go.
  reload_weapon_from_bulletpants(ch, gun, ammotype);
}

ACMD(do_eject)
{
  struct obj_data *weapon = GET_EQ(ch, WEAR_WIELD);
  if (!weapon || !WEAPON_IS_GUN(weapon)) {
    send_to_char("You're not wielding a firearm.\r\n", ch);
    return;
  }

  if (!weapon->contains) {
    send_to_char(ch, "%s is already empty.\r\n", capitalize(GET_OBJ_NAME(weapon)));
    return;
  }

  struct obj_data *magazine = weapon->contains;

  if (GET_OBJ_TYPE(magazine) != ITEM_GUN_MAGAZINE) {
    send_to_char("^YSomething has gone really wrong.^n Staff have been automatically alerted, but you should DM Lucien on Discord as well. Do not junk or otherwise get rid of this weapon, it has stuff in it that's not a magazine!\r\n", ch);
    snprintf(buf, sizeof(buf), "^RSYSERR^g: Stranded objects in %s's %s!", GET_CHAR_NAME(ch), GET_OBJ_NAME(GET_EQ(ch, WEAR_WIELD)));
    mudlog(buf, ch, LOG_SYSLOG, TRUE);
    const char *ptr = generate_new_loggable_representation(GET_EQ(ch, WEAR_WIELD));
    mudlog(ptr, ch, LOG_SYSLOG, TRUE);
    delete [] ptr;
    return;
  }

  FAILURE_CASE_PRINTF(!IS_SENATOR(ch) && IS_OBJ_STAT(weapon, ITEM_EXTRA_STAFF_ONLY),
                      "You're not able to eject the ammo from %s.", decapitalize_a_an(weapon));
  FAILURE_CASE_PRINTF(!IS_SENATOR(ch) && GET_MAGAZINE_AMMO_TYPE(magazine) == AMMO_AV, 
                      "%s is loaded with special ammo that isn't ready for players to collect yet.", CAP(GET_OBJ_NAME(weapon)));

  // Strip out the ammo and put it in your bullet pants, then destroy the mag.
  int had_rounds = GET_MAGAZINE_AMMO_COUNT(magazine);
  update_bulletpants_ammo_quantity(ch, GET_MAGAZINE_BONDED_ATTACKTYPE(magazine), GET_MAGAZINE_AMMO_TYPE(magazine), GET_MAGAZINE_AMMO_COUNT(magazine));
  obj_from_obj(magazine);
  extract_obj(magazine);
  magazine = NULL;
  if (GET_WEAPON_MAX_AMMO(weapon) == 1) {
    if (GET_WEAPON_FIREMODE(weapon) == MODE_SS && GET_WEAPON_SKILL(weapon) == SKILL_RIFLES) {
      if (had_rounds > 0) {
        act("$n locks back the bolt on $p, catching and pocketing the round that pops out.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_ROOM);
        act("You lock back the bolt on $p, catching and pocketing the round that pops out.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_CHAR);
      } else {
        act("$n locks back the bolt on $p, revealing an empty chamber.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_ROOM);
        act("You lock back the bolt on $p, revealing an empty chamber.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_CHAR);
      }
    } else if (GET_WEAPON_SKILL(weapon) == SKILL_SHOTGUNS || GET_WEAPON_SKILL(weapon) == SKILL_ASSAULT_CANNON) {
      act("$n ejects and pockets a shell from $p.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_ROOM);
      act("You eject and pocket a shell from $p.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_CHAR);
    } else {
      act("$n ejects and pockets a round from $p.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_ROOM);
      act("You eject and pocket a round from $p.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_CHAR);
    }
  } else {
    act("$n ejects and pockets a magazine from $p.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_ROOM);
    act("You eject and pocket a magazine from $p.", FALSE, ch, GET_EQ(ch, WEAR_WIELD), NULL, TO_CHAR);
  }

  // Ejecting a magazine costs a simple action.
  GET_INIT_ROLL(ch) -= 5;

  // If it has a bayonet and you're in combat, you charge forth.
  if (FIGHTING(ch)) {
    if (does_weapon_have_bayonet(weapon)) {
      send_to_char("With your weapon empty, you decide to do a bayonet charge!\r\n", ch);
      act("$n lets out a banshee screech and charges in with $s bayonet!", FALSE, ch, NULL, NULL, TO_ROOM);
    } else {
      send_to_char("With your weapon empty, you charge in for some dirty buttstrokes!\r\n", ch);
      act("$n lets out a banshee screech and charges in for a melee brawl!", FALSE, ch, NULL, NULL, TO_ROOM);
    }
    // Remove the still-approaching flag.
    if (AFF_FLAGGED(FIGHTING(ch), AFF_APPROACH)) {
      AFF_FLAGS(FIGHTING(ch)).RemoveBit(AFF_APPROACH);
    }
  }
}

ACMD(do_attach)
{
  struct veh_data *veh = NULL;
  struct obj_data *item = NULL, *item2 = NULL;
  int j;

  argument = any_one_arg(argument, buf1);
  argument = any_one_arg(argument, buf2);
  argument = one_argument(argument, arg);

  if (!*buf1 || !*buf2) {
    send_to_char("You need to attach something to something else.\r\n", ch);
    return;
  }
  if (*arg) {
    if (!(veh = get_veh_list(buf1, ch->in_veh ? ch->in_veh->carriedvehs : ch->in_room->vehicles, ch))) {
      send_to_char(ch, "You don't see any vehicles named '%s' here.\r\n", buf1);
      return;
    }
    if (veh->type != VEH_DRONE) {
      send_to_char("You have to be inside to attach that.\r\n", ch);
      return;
    }
    strlcpy(buf1, buf2, sizeof(buf1));
    strlcpy(buf2, arg, sizeof(buf2));
  } else
    veh = ch->in_veh;
  if (veh && (j = atoi(buf2)) >= 0) {
    if (!(item = get_obj_in_list_vis(ch, buf1, ch->carrying))) {
      send_to_char("Attach what?\r\n", ch);
      return;
    }
    if (GET_OBJ_TYPE(item) != ITEM_WEAPON) {
      send_to_char(ch, "%s is not a weapon you can attach to %s.\r\n", capitalize(GET_OBJ_NAME(item)), GET_VEH_NAME(veh));
      return;
    }
    if (IS_OBJ_STAT(item, ITEM_EXTRA_STAFF_ONLY)) {
      send_to_char(ch, "You're not able to use %s- it's been restricted by staff.\r\n", GET_OBJ_NAME(item));
      return;
    }
    for (item2 = veh->mount; item2; item2 = item2->next_content)
      if (--j < 0)
        break;
    if (!item2) {
      send_to_char("There aren't that many mounts.\r\n", ch);
      return;
    }
    if (mount_has_weapon(item2)) {
      send_to_char("There is already a weapon mounted on it.\r\n", ch);
      return;
    }
    if (veh->locked && GET_IDNUM(ch) != veh->owner) {
      send_to_char("The mount is locked.\r\n", ch);
      return;
    }
    if (!WEAPON_IS_GUN(item)) {
      send_to_char(ch, "%s isn't a gun, there'd be no point in attaching it to a mount.\r\n", capitalize(GET_OBJ_NAME(item)));
      return;
    }
    if (veh->usedload + GET_OBJ_WEIGHT(item) > veh->load) {
      send_to_char(ch, "%s would put %s over its load limit!\r\n", capitalize(GET_OBJ_NAME(item)), GET_VEH_NAME(veh));
      return;
    }
    switch (GET_WEAPON_SKILL(item)) {
      case SKILL_GUNNERY:
      case SKILL_MACHINE_GUNS:
      case SKILL_MISSILE_LAUNCHERS:
      case SKILL_ASSAULT_CANNON:
        if (GET_OBJ_VAL(item2, 1) < 2) {
          send_to_char("You need a hardpoint or larger to mount this weapon in.\r\n", ch);
          return;
        }
        if (veh->type == VEH_DRONE && GUN_IS_HEAVY_WEAPON(item) && !find_workshop(ch, TYPE_VEHICLE)) {
          send_to_char("That mounting system is complex! You can only mount heavy weapons with the help of a vehicle workshop.\r\n", ch);
          return;
        }
        break;
    }
    veh->usedload += GET_OBJ_WEIGHT(item);
    obj_from_char(item);
    obj_to_obj(item, item2);
    send_to_char(ch, "You mount %s on %s.\r\n", GET_OBJ_NAME(item), GET_OBJ_NAME(item2));
    act("$n mounts $p on $P.", FALSE, ch, item, item2, TO_ROOM);
    return;
  } // End of vehicle weapon attachment.

  if (!(item = get_obj_in_list_vis(ch, buf1, ch->carrying))) {
    send_to_char(ch, "You don't seem to have any '%s'.\r\n", buf1);
    if ((veh = get_veh_list(buf1, ch->in_veh ? ch->in_veh->carriedvehs : ch->in_room->vehicles, ch))) {
      if (veh->type == VEH_DRONE) {
        send_to_char("(To attach a weapon to a drone, use ^WATTACH <drone> <weapon> <mount number>^n.)\r\n", ch);
      } else {
        send_to_char("(To attach a weapon to a non-drone, enter the vehicle, then use ^WATTACH <weapon> <mount number>^n.)\r\n", ch);
      }
    }
    return;
  }

  if (GET_OBJ_TYPE(item) != ITEM_GUN_ACCESSORY) {
    send_to_char(ch, "%s is not a weapon accessory.\r\n", capitalize(GET_OBJ_NAME(item)));
    if ((veh = get_veh_list(buf2, ch->in_veh ? ch->in_veh->carriedvehs : ch->in_room->vehicles, ch))) {
      if (veh->type == VEH_DRONE) {
        send_to_char("(To attach a weapon to a drone, use ^WATTACH <drone> <weapon> <mount number>^n.)\r\n", ch);
      } else {
        send_to_char("(To attach a weapon to a non-drone, enter the vehicle, then use ^WATTACH <weapon> <mount number>^n.)\r\n", ch);
      }
    }
    return;
  }

  if (!(item2 = get_obj_in_list_vis(ch, buf2, ch->carrying))) {
    if (!(item2 = get_obj_in_list_vis(ch, buf2, GET_EQ(ch, WEAR_WIELD))) && !(item2 = get_obj_in_list_vis(ch, buf2, GET_EQ(ch, WEAR_HOLD)))) {
      send_to_char(ch, "You don't seem to have any '%s'.\r\n", buf2);
      return;
    } else if (GET_OBJ_TYPE(item2) != ITEM_WEAPON) {
      send_to_char(ch, "%s is not a firearm.\r\n", capitalize(GET_OBJ_NAME(item)));
      return;
    } else {
      send_to_char(ch, "You'll have a hard time attaching anything to %s while you're wielding it.\r\n", GET_OBJ_NAME(item2));
      return;
    }
  }

  if (GET_OBJ_TYPE(item2) != ITEM_WEAPON) {
    send_to_char(ch, "%s is not a firearm.\r\n", capitalize(GET_OBJ_NAME(item)));
    return;
  }

  // If we failed to attach it, don't destroy the attachment.
  if (!attach_attachment_to_weapon(item, item2, ch, GET_ACCESSORY_ATTACH_LOCATION(item)))
    return;

  // Trash the actual accessory object-- the game will look it up by vnum if it's ever needed.
  obj_from_char(item);
  extract_obj(item);
}

ACMD(do_unattach)
{
  struct veh_data *veh;
  struct obj_data *item, *gun;
  int i, j;
  bool found = FALSE;

  argument = any_one_arg(argument, buf1);
  argument = any_one_arg(argument, buf2);
  if ((veh = get_veh_list(buf1, ch->in_veh ? ch->in_veh->carriedvehs : ch->in_room->vehicles, ch))) {
    if (veh->type != VEH_DRONE) {
      send_to_char("You have to be inside to unattach that.\r\n", ch);
      return;
    }
  } else
    veh = ch->in_veh;

  if (veh && (j = atoi(veh->type == VEH_DRONE ? buf2 : buf1)) >= 0) {
    for (item = veh->mount; item; item = item->next_content)
      if (--j < 0)
        break;
    if (!item)
      send_to_char("There aren't that many mounts.\r\n", ch);
    else if (item->worn_by)
      send_to_char(ch, "Someone is manning that mount.\r\n");
    else if (!((gun = get_mount_weapon(item)) || (gun = item->contains)))
      send_to_char(ch, "There isn't anything mounted on %s.\r\n", GET_OBJ_NAME(item));
    else {
      if (veh->locked && GET_IDNUM(ch) != veh->owner) {
        send_to_char(ch, "%s is locked in place.\r\n", capitalize(GET_OBJ_NAME(gun)));
        return;
      }

      if (can_take_obj_from_anywhere(ch, gun)) {
        obj_from_obj(gun);
        obj_to_char(gun, ch);
        send_to_char(ch, "You remove %s from %s.\r\n", GET_OBJ_NAME(gun), GET_OBJ_NAME(item));
        act("$n removes $p from $P.", FALSE, ch, gun, item, TO_ROOM);
        // TODO: Will this cause the vehicle load to go negative in the case of a gun ammo box?
        veh->usedload -= GET_OBJ_WEIGHT(gun);

        while (item->contains) {
          struct obj_data *removed_thing = item->contains;
          obj_from_obj(removed_thing);
          obj_to_char(removed_thing, ch);
          send_to_char(ch, "You also remove %s from %s.\r\n", GET_OBJ_NAME(removed_thing), GET_OBJ_NAME(item));
        }
      } else
        send_to_char(ch, "You can't seem to hold it.\r\n");
    }
    return;
  }
  if (!*buf1 || !*buf2) {
    send_to_char("You need to unattach something from something else.\r\n", ch);
    return;
  }
  if (!(gun = get_obj_in_list_vis(ch, buf2, ch->carrying))) {
    send_to_char(ch, "You don't seem to have a '%s'.\r\n", buf2);
    return;
  }

  if (GET_OBJ_TYPE(gun) != ITEM_WEAPON) {
    send_to_char("You can only unattach accessories from weapons.\r\n", ch);
    return;
  }

  if (IS_OBJ_STAT(gun, ITEM_EXTRA_STAFF_ONLY) || GET_OBJ_QUEST_CHAR_ID(gun)) {
    send_to_char(ch, "You're not able to modify %s.\r\n", GET_OBJ_NAME(gun));
    return;
  }

  for (i = ACCESS_LOCATION_TOP; i <= ACCESS_LOCATION_UNDER && !found; i++)
    if (GET_OBJ_VAL(gun, i) > 0 && isname(buf1, short_object(GET_OBJ_VAL(gun, i), 1))) {
      found = TRUE;
      break;
    }

  if (!found) {
    snprintf(buf, sizeof(buf), "There doesn't seem to be %s %s attached to $p.", AN(buf1), buf1);
    act(buf, FALSE, ch, gun, 0, TO_CHAR);
    return;
  }

  item = unattach_attachment_from_weapon(i, gun, ch);
  if (item)
    obj_to_char(item, ch);
}

ACMD(do_treat)
{
  struct char_data *vict;
  int target = 0, skill = 0;
  bool kit = FALSE, shop = FALSE;

  if (subcmd && (!IS_NPC(ch) || !(GET_MOB_SPEC(ch) || GET_MOB_SPEC2(ch))))
    return;

  FAILURE_CASE(IS_ASTRAL(ch), "You can't physically treat someone while projecting.");
  FAILURE_CASE(CH_IN_COMBAT(ch), "Administer first aid while fighting?!?");
  FAILURE_CASE(!*argument, "Syntax: TREAT <target>");

  any_one_arg(argument, arg);

  if (!(vict = get_char_room_vis(ch, arg))) {
    send_to_char(ch, "You can't seem to find a '%s' here.\r\n", arg);
    return;
  }

  FAILURE_CASE(IS_SENATOR(ch) && !access_level(ch, LVL_ADMIN) && !IS_NPC(vict) && !IS_SENATOR(vict), "Staff can't treat players this way. Use the RESTORE command if you have it.");
  FAILURE_CASE(CH_IN_COMBAT(vict), "You can't treat someone who's in combat!");
  FAILURE_CASE(GET_PHYSICAL(vict) == GET_MAX_PHYSICAL(vict), "They don't need your help.");

  // There's a LAST_HEAL cap, unless the person is morted-- then you can attempt regardless.
  // Since mages and adepts have additional healing tools (heal spell, empathic), max-cap chars (aka mundanes) get more attempts.
  // Max-skill mages and adepts: 3 total treat attempts. Max-skill mundane: 5 total treat attempts.
  int biotech_cap = MAX(0, GET_SKILL(ch, SKILL_BIOTECH) / 4) + (GET_SKILL(ch, SKILL_BIOTECH) >= LEARNED_LEVEL ? 1 : 0);
  if (LAST_HEAL(vict) > biotech_cap && GET_PHYSICAL(vict) >= 100) {
    snprintf(buf, sizeof(buf), "LAST_HEAL($n for $N): %d > 1/3rd biotech (%d), so can't treat.", LAST_HEAL(vict), biotech_cap);
    act(buf, FALSE, ch, 0, vict, TO_ROLLS);
    if (ch == vict) {
      send_to_char(ch, "You've been healed too recently for that.\r\n");
    } else {
      act("$N has been treated too recently for you to try again.", FALSE, ch, 0, vict, TO_CHAR);
    }
    return;
  }

  if (GET_PHYSICAL(vict) < 100)
    target = 10;
  else if (GET_PHYSICAL(vict) <= (GET_MAX_PHYSICAL(vict) * 2/5))
    target = 8;
  else if (GET_PHYSICAL(vict) <= (GET_MAX_PHYSICAL(vict) * 7/10))
    target = 6;
  else if (GET_PHYSICAL(vict) < GET_MAX_PHYSICAL(vict))
    target = 4;
  else {
    if (ch == vict) {
      send_to_char(ch, "You don't need treatment.\r\n");
    } else {
      act("$N doesn't need to be treated.", FALSE, ch, 0, vict, TO_CHAR);
    }

    if (subcmd) {
      char buf[400];
      snprintf(buf, sizeof(buf), "%s Treatment will do you no good.", GET_CHAR_NAME(vict));
      do_say(ch, buf, 0, SCMD_SAYTO);
    }
    return;
  }

  FAILURE_CASE(GET_NUYEN(ch) < 150, "You'll need 150 nuyen on hand to cover the cost of supplies.");
  lose_nuyen(ch, 150, NUYEN_OUTFLOW_GENERIC_SPEC_PROC);

  char rbuf[1000];
  snprintf(rbuf, sizeof(rbuf), "Treat TN: Base %d", target);

  if (ROOM_FLAGGED(vict->in_room, ROOM_STERILE)) {
    if (GET_APARTMENT(vict->in_room)) {
      // To get the benefit, the apartment must be owned with a valid lease, and you must be the owner or a guest.
      if (GET_APARTMENT(vict->in_room)->is_owner_or_guest_with_valid_lease(ch)) {
        target -= 2;
        strlcat(rbuf, ", -2 for sterile apartment", sizeof(rbuf));
      } else {
        strlcat(rbuf, ", room is sterile apartment but you're not an owner or guest", sizeof(rbuf));
      }
    } else {
      target -= 2;
      strlcat(rbuf, ", -2 for sterile room", sizeof(rbuf));
    }
  }

  skill = get_skill(ch, SKILL_BIOTECH, target);

  if (find_workshop(ch, TYPE_MEDICAL))
    shop = TRUE;

  kit = has_kit(ch, TYPE_MEDICAL);

  if (!kit && !subcmd && !shop) {
    strlcat(rbuf, ", +4 for no tools", sizeof(rbuf));
    target += 4;
  }
  else if (!shop) {
    strlcat(rbuf, ", +1 for kit only", sizeof(rbuf));
    target++;
  }

  if (GET_REAL_BOD(vict) >= 10) {
    strlcat(rbuf, ", -3 for great vict bod", sizeof(rbuf));
    target -= 3;
  } else if (GET_REAL_BOD(vict) >= 7) {
    strlcat(rbuf, ", -2 for good vict bod", sizeof(rbuf));
    target -= 2;
  } else if (GET_REAL_BOD(vict) >= 4) {
    strlcat(rbuf, ", -1 for okay vict bod", sizeof(rbuf));
    target--;
  }

  if (GET_REAL_MAG(vict) > 0) {
    strlcat(rbuf, ", +2 for treating magically-active", sizeof(rbuf));
    target += 2;
  }

  // House rule: If you've been treated recently, the TN goes up, but you can still try it.
  if (LAST_HEAL(vict) > 0) {
    // If you change this formula, remember to change the displayed TN in do_diagnose.
    int tn_increase = MIN(LAST_HEAL(vict) * 3/2, 8);
    snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), ", +%d for recent heal attempt", tn_increase);
    target += tn_increase;
  }

  // Cap the TN.
  if (target > 12) {
    strlcat(rbuf, ". TN capped to 12", sizeof(rbuf));
    target = 12;
  }

  if (ch == vict) {
    send_to_char(ch, "You begin to treat yourself.\r\n");
    act("$n begins to treat $mself.", TRUE, ch, 0, vict, TO_NOTVICT);
  } else {
    act("You begin to treat $N.", TRUE, ch, 0, vict, TO_CHAR);
    act("$n begins to treat $N.", TRUE, ch, 0, vict, TO_NOTVICT);
  }

  int successes = success_test(skill, target);
  snprintf(ENDOF(rbuf), sizeof(rbuf) - strlen(rbuf), ". Rolled %d dice VS TN %d and got %d success%s.", skill, target, successes, successes == 1 ? "" : "es");
  act(rbuf, FALSE, ch, 0, 0, TO_ROLLS);

  if (successes > 0) {
    // Rectify negative mental.
    if (GET_MENTAL(vict) < 0) {
      GET_MENTAL(vict) = MAX(GET_MAX_MENTAL(vict), 0);
    }

    // Add a box of health. They get a second box if they're still mortally wounded.
    GET_PHYSICAL(vict) = MIN(GET_MAX_PHYSICAL(vict), GET_PHYSICAL(vict) + 100);
    if (GET_PHYSICAL(vict) <= 0)
      GET_PHYSICAL(vict) = MIN(GET_MAX_PHYSICAL(vict), GET_PHYSICAL(vict) + 100);

    // Tack on additional boxes for good rolls.
    int extra_heal = successes / 3;
    if (extra_heal > 0) {
      send_to_char("Your treatment was highly successful!\r\n", ch);
      act("$n's treatment was highly successful!", TRUE, ch, 0, 0, TO_ROOM);
      GET_PHYSICAL(vict) = MIN(GET_MAX_PHYSICAL(vict), GET_PHYSICAL(vict) + extra_heal * 100);
    }

    // Update position to bring them up from downed.
    update_pos(vict);

    // Send a message.
    act("$N appears better.", FALSE, ch, 0, vict, TO_NOTVICT);

    if (ch == vict) {
      send_to_char(ch, "The pain seems significantly better.\r\n");
    } else {
      act("$N appears better.", FALSE, ch, 0, vict, TO_CHAR);
      act("The pain seems significantly less after $n's treatment.",
          FALSE, ch, 0, vict, TO_VICT);
    }
  } else {
    if (ch == vict) {
      send_to_char(ch, "Your treatment does nothing for your wounds.\r\n");
    } else {
      act("Your treatment does nothing for $N.", FALSE, ch, 0, vict, TO_CHAR);
      act("$n's treatment doesn't help your wounds.", FALSE, ch, 0, vict, TO_VICT);
    }
  }

  // Regardless of success or failure, increment last_heal to discourage spam. Cap increment to avoid being locked out of treat forever.
  LAST_HEAL(vict) = MIN(8, LAST_HEAL(vict) + 1);

  // Treater gets a wait state.
  WAIT_STATE(ch, 2 RL_SEC);

  SendGMCPCharVitals(vict); // Update State
}

ACMD(do_astral)
{
  struct char_data *astral;
  int r_num;

  one_argument(argument, arg);

  if (GET_TRADITION(ch) != TRAD_SHAMANIC && GET_TRADITION(ch) != TRAD_HERMETIC &&
      !access_level(ch, LVL_ADMIN) && !(GET_TRADITION(ch) == TRAD_ADEPT &&
                                        GET_POWER(ch, ADEPT_PERCEPTION) > 0 && subcmd == SCMD_PERCEIVE)) {
    send_to_char("You have no sense of the astral plane.\r\n", ch);
    return;
  }

  if (IS_NPC(ch))
    return;

  if (subcmd == SCMD_PROJECT
      && GET_ASPECT(ch) != ASPECT_FULL
      && !(GET_TRADITION(ch) == TRAD_HERMETIC && (GET_ASPECT(ch) >= ASPECT_EARTHMAGE && GET_ASPECT(ch) <= ASPECT_WATERMAGE)))
  {
    send_to_char(ch, "As %s %s, you do not have enough control over the astral plane to do that.\r\n", AN(aspect_names[GET_ASPECT(ch)]), aspect_names[GET_ASPECT(ch)]);
    return;
  }

  if (IS_PROJECT(ch)) {
    send_to_char("But you are already projecting! (Did you mean to ^WRETURN^n?)\r\n", ch);
    return;
  }

  if (subcmd == SCMD_PERCEIVE) {
    FAILURE_CASE(IS_GHOUL(ch) || IS_DRAGON(ch), "As a dual-natured being, you can't turn off your astral sight.");
    if (PLR_FLAGGED(ch, PLR_PERCEIVE)) {
      PLR_FLAGS(ch).RemoveBit(PLR_PERCEIVE);
      send_to_char("You return to your physical senses.\r\n", ch);
    } else {
      PLR_FLAGS(ch).SetBit(PLR_PERCEIVE);
      send_to_char("Your physical body seems distant, as the astral plane slides into view.\r\n", ch);
    }
    return;
  }

  // It's projection (boogie woogie woogie)
  if (!can_take_exclusive_magical_action(ch, "projecting")) {
    // message sent in function
    return;
  }

  // Having the check here means it applies only to projection, not to perceiving.
  if (IS_WORKING(ch)) {
    send_to_char(TOOBUSY, ch);
    return;
  }

  if (ch->desc->original) {
    send_to_char("You can't project now.\r\n", ch);
    return;
  } else if (CH_IN_COMBAT(ch)) {
    send_to_char("You can't project while fighting!\r\n", ch);
    return;
  } else if (!ch->player_specials || ch->player_specials == &dummy_mob) {
    send_to_char("That won't work, for some reason.\r\n", ch);
    return;
  }

  if ((r_num = real_mobile(22)) < 0) {
    log("No astral mob");
    send_to_char("The astral plane is strangely inaccessible...\r\n", ch);
    return;
  }

  if (PLR_FLAGGED(ch, PLR_PERCEIVE) && !(IS_GHOUL(ch) || IS_DRAGON(ch))) {
    PLR_FLAGS(ch).RemoveBit(PLR_PERCEIVE);
    send_to_char("You briefly return your perception to your physical senses.\r\n", ch);
  }

  if (!ch->player.astral_text.keywords) {
    snprintf(buf3, sizeof(buf3), "reflection %s", GET_CHAR_NAME(ch));
    ch->player.astral_text.keywords = str_dup(buf3);
  } if (!ch->player.astral_text.name)
    ch->player.astral_text.name = str_dup("a reflection");
  if (!ch->player.astral_text.room_desc) {
    ch->player.astral_text.room_desc = str_dup("The reflection of some physical being stands here.\r\n");
  } else if (!str_str(ch->player.astral_text.room_desc, "\r\n")) {
    snprintf(buf3, sizeof(buf3), "%s\r\n", ch->player.astral_text.room_desc);
    delete [] ch->player.astral_text.room_desc;
    ch->player.astral_text.room_desc = str_dup(buf3);
  }

  GET_POS(ch) = POS_SITTING;
  astral = read_mobile(r_num, REAL);

  astral->player.physical_text.keywords  = ch->player.astral_text.keywords;
  astral->player.physical_text.name      = ch->player.astral_text.name;
  astral->player.physical_text.room_desc = ch->player.astral_text.room_desc;
  astral->player.physical_text.look_desc = ch->player.astral_text.look_desc;

  GET_PHYSICAL(astral) = GET_PHYSICAL(ch);
  GET_MENTAL(astral) = GET_MENTAL(ch);

  GET_REAL_STR(astral) = GET_CHA(ch);
  GET_STR(astral) = GET_CHA(ch);
  GET_REAL_QUI(astral) = GET_INT(ch);
  GET_QUI(astral) = GET_INT(ch);
  GET_REAL_BOD(astral) = GET_WIL(ch);
  GET_BOD(astral) = GET_WIL(ch);
  GET_REAL_REA(astral) = GET_INT(ch);
  GET_REA(astral) = GET_INT(ch);
  astral->real_abils.mag = GET_MAG(ch);
  GET_MAG(astral) = GET_MAG(ch);
  GET_REAL_INT(astral) = GET_INT(ch);
  GET_INT(astral) = GET_INT(ch);
  GET_REAL_WIL(astral) = GET_WIL(ch);
  GET_WIL(astral) = GET_WIL(ch);
  GET_REAL_CHA(astral) = GET_REAL_CHA(ch);
  GET_CHA(astral) = GET_REAL_CHA(ch);
  astral->real_abils.ess = GET_ESS(ch);
  GET_ESS(astral) = GET_ESS(ch);
  GET_TRADITION(astral) = GET_TRADITION(ch);
  GET_TOTEM(astral) = GET_TOTEM(ch);
  GET_ALIASES(astral) = GET_ALIASES(ch);

  // Copy over skills.
  for (int i = 0; i < MAX_SKILLS; i++)
    astral->char_specials.saved.skills[i][SKILLARRAY_LEARNED_VALUE] = ch->char_specials.saved.skills[i][SKILLARRAY_LEARNED_VALUE];
  // Copy over metamagics.
  for (int i = 0; i < META_MAX; i++)
    SET_METAMAGIC(astral, i, GET_METAMAGIC(ch, i));
  GET_GRADE(astral) = GET_GRADE(ch);
  GET_ASTRAL(astral) = GET_ASTRAL(ch);
  GET_COMBAT_POOL(astral) = GET_ASTRAL(ch);
  GET_MAGIC_POOL(astral) = GET_MAGIC_POOL(ch);
  GET_PLAYER_MEMORY(astral) = GET_PLAYER_MEMORY(ch);

  if (ch->in_veh)
    char_to_room(astral, ch->in_veh->in_room);
  else
    char_to_room(astral, ch->in_room);

  int i = 0;
  for (; i < NUM_WEARS; i++)
    if (GET_EQ(ch, i) && GET_OBJ_TYPE(GET_EQ(ch, i)) == ITEM_FOCUS && GET_OBJ_VAL(GET_EQ(ch, i), 2) == GET_IDNUM(ch) &&
        GET_OBJ_VAL(GET_EQ(ch, i), 4)) {
      struct obj_data *obj = read_object(GET_OBJ_VNUM(GET_EQ(ch, i)), VIRTUAL, OBJ_LOAD_REASON_ASTRAL_PROJECTION);
      for (int x = 0; x < NUM_OBJ_VALUES; x++)
        GET_OBJ_VAL(obj, x) = GET_OBJ_VAL(GET_EQ(ch, i), x);
      if (GET_EQ(ch, i)->restring)
        obj->restring = str_dup(GET_EQ(ch, i)->restring);
      equip_char(astral, obj, i);
    }
  affect_total(astral);
  ch->desc->character = astral;
  ch->desc->original = ch;

  astral->desc = ch->desc;
  ch->desc = NULL;

  act("$n leaves $s body behind, entering a deep trance.", TRUE, ch, 0, astral, TO_NOTVICT);
  act("You enter the Astral Plane.", FALSE, astral, 0, 0, TO_CHAR);
  act("$n swirls into view.", TRUE, astral, 0, 0, TO_ROOM);

  // Transfer over casting pools.
  set_casting_pools(astral, GET_CASTING(ch), GET_DRAIN(ch), GET_SDEFENSE(ch), GET_REFLECT(ch), FALSE);

  PLR_FLAGS(ch).SetBit(PLR_PROJECT);
  look_at_room(astral, 1, 0);
}

ACMD(do_customize)
{
  if (CH_IN_COMBAT(ch)) {
    send_to_char("You can't customize your descriptions while fighting!\r\n", ch);
    return;
  }

  if (IS_NPC(ch)) {
    send_to_char("You can't right now.\r\n", ch);
    return;
  }

  skip_spaces(&argument);
  if (!*argument) {
     send_to_char(ch, "Usage: customize <persona/physical%s/background>, e.g. CUSTOMIZE PHYSICAL\r\n", 
                  (GET_TRADITION(ch) == TRAD_SHAMANIC || GET_TRADITION(ch) == TRAD_HERMETIC) && GET_ASPECT(ch) == ASPECT_FULL ? "/reflection" : "");
    return;
  }
  if (is_abbrev(argument, "physical"))
    STATE(ch->desc) = CON_FCUSTOMIZE;
  else if (is_abbrev(argument, "persona")) {
    // Error messages sent during call.
    if (!get_datajack(ch, FALSE))
      return;
      
    STATE(ch->desc) = CON_PCUSTOMIZE;
  } else if (is_abbrev(argument, "reflection")) {
    if (!IS_SENATOR(ch) && GET_TRADITION(ch) != TRAD_SHAMANIC &&
        GET_TRADITION(ch) != TRAD_HERMETIC) {
      send_to_char("Only awakened characters can customize their astral reflection.\r\n", ch);
      return;
    }
    STATE(ch->desc) = CON_ACUSTOMIZE;
  } else if (is_abbrev(argument, "background"))
    STATE(ch->desc) = CON_BCUSTOMIZE;
  else {
    send_to_char(ch, "Usage: customize <persona/physical%s/background>, e.g. CUSTOMIZE PHYSICAL\r\n", 
                 (GET_TRADITION(ch) == TRAD_SHAMANIC || GET_TRADITION(ch) == TRAD_HERMETIC) && GET_ASPECT(ch) == ASPECT_FULL ? "/reflection" : "");
    return;
  }

  PLR_FLAGS(ch).SetBit(PLR_CUSTOMIZE);

  send_to_char("Do you wish to customize your descriptions?\r\n", ch);

  ch->desc->edit_mode = CEDIT_CONFIRM_EDIT;
}

void cedit_disp_menu(struct descriptor_data *d, int mode)
{
  CLS(CH);
  if (STATE(d) == CON_BCUSTOMIZE) {
    send_to_char(CH, "1) Character Background: ^c%s^n", d->edit_mob->player.background);
  } else {
    send_to_char(CH, "1) Alias: %s%s%s\r\n", CCCYN(CH, C_CMP),
                 d->edit_mob->player.physical_text.keywords, CCNRM(CH, C_CMP));
    send_to_char(CH, "2) Short Description: %s%s%s\r\n", CCCYN(CH, C_CMP),
                 d->edit_mob->player.physical_text.name, CCNRM(CH, C_CMP));
    if (STATE(d) == CON_FCUSTOMIZE)
      send_to_char(CH, "3) Voice: %s%s%s\r\n", CCCYN(CH, C_CMP),
                   d->edit_mob->player.physical_text.room_desc, CCNRM(CH, C_CMP));
    else
      send_to_char(CH, "3) Room description: %s%s%s\r\n", CCCYN(CH, C_CMP),
                   d->edit_mob->player.physical_text.room_desc, CCNRM(CH, C_CMP));
    send_to_char(CH, "4) Look description: %s%s%s\r\n", CCCYN(CH, C_CMP),
                 d->edit_mob->player.physical_text.look_desc, CCNRM(CH, C_CMP));
    if (STATE(d) == CON_FCUSTOMIZE)
    {
      send_to_char(CH, "5) Arriving Text: ^c%s^n\r\n", d->edit_mob->char_specials.arrive);
      send_to_char(CH, "6) Leaving Text:  ^c%s^n\r\n", d->edit_mob->char_specials.leave);

      send_to_char(CH, "Preview:\r\n  %s %s the north.\r\n", d->edit_mob->player.physical_text.name, d->edit_mob->char_specials.arrive);
      send_to_char(CH, "  %s %s north.\r\n", d->edit_mob->player.physical_text.name, d->edit_mob->char_specials.leave);

      send_to_char(CH, "7) Change Height: ^c%dcm^n\r\n", GET_HEIGHT(CH));
      send_to_char(CH, "8) Change Weight: ^c%dkg^n\r\n", GET_WEIGHT(CH));

      {
        struct room_data *error_suppressor = d->edit_mob->in_room;
        d->edit_mob->in_room = &world[1];

        // Prepend the number and qualifier...
        send_to_char("\r\n9) Change Lifestyle: ", CH);

        // Send the string. Splitting it like this capitalizes the string.
        char colorized_lifestyle[1000];
        snprintf(colorized_lifestyle, sizeof(colorized_lifestyle), "^c%s^n", get_lifestyle_string(d->edit_mob));
        act(colorized_lifestyle, FALSE, d->edit_mob, 0, CH, TO_VICT_FORCE);

        d->edit_mob->in_room = error_suppressor;
      }

      send_to_char(CH, "A) Optional Extra Descriptions (^c%ld^n/^c%d^n set)\r\n", GET_CHAR_EXDESCS(d->edit_mob).size(), GET_CHAR_MAX_EXDESCS(CH));
    }
  }
  if (mode)
    send_to_char(CH, "q) Quit\r\nLine invalid (max %d characters, min 5); function aborted.\r\n"
                 "Enter your choice:\r\n", LINE_LENGTH - 1);
  else
    send_to_char("q) Quit\r\nEnter your choice:\r\n", CH);
  d->edit_mode = CEDIT_MAIN_MENU;
}

void cedit_parse(struct descriptor_data *d, char *arg)
{
  if (check_for_banned_content(arg, CH, MODERATION_MODE_CHARACTER_DESCRIPTIONS)) {
    cedit_disp_menu(d, 0);
    return;
  }

  char buf3[MAX_STRING_LENGTH*10];
  switch (d->edit_mode)
  {
  case CEDIT_CONFIRM_EDIT:
    switch (*arg) {
    case 'y':
    case 'Y':
      d->edit_mob = GetCh();
      d->edit_mob->player_specials = new player_special_data;

      // Copy over lifestyle-impacting information.
      GET_PRONOUNS(d->edit_mob) = GET_PRONOUNS(CH);
      GET_BEST_NORMAL_LIFESTYLE(d->edit_mob) = GET_BEST_NORMAL_LIFESTYLE(CH);
      GET_BEST_GARAGE_LIFESTYLE(d->edit_mob) = GET_BEST_GARAGE_LIFESTYLE(CH);

      if (STATE(d) == CON_BCUSTOMIZE)
        d->edit_mob->player.background = str_dup(CH->player.background);
      else if (STATE(d) == CON_FCUSTOMIZE) {
        d->edit_mob->player.physical_text.keywords =
          str_dup(CH->player.physical_text.keywords);
        d->edit_mob->player.physical_text.name =
          str_dup(CH->player.physical_text.name);
        d->edit_mob->player.physical_text.room_desc =
          str_dup(CH->player.physical_text.room_desc);
        d->edit_mob->player.physical_text.look_desc =
          str_dup(CH->player.physical_text.look_desc);
        d->edit_mob->char_specials.arrive = str_dup(CH->char_specials.arrive);
        d->edit_mob->char_specials.leave = str_dup(CH->char_specials.leave);
        set_lifestyle_string(d->edit_mob, get_lifestyle_string(CH));
        clone_exdesc_vector_to_edit_mob_for_editing(d);
      } else if (STATE(d) == CON_PCUSTOMIZE) {
        d->edit_mob->player.physical_text.keywords =
          str_dup(CH->player.matrix_text.keywords);
        d->edit_mob->player.physical_text.name =
          str_dup(CH->player.matrix_text.name);
        d->edit_mob->player.physical_text.room_desc =
          str_dup(CH->player.matrix_text.room_desc);
        d->edit_mob->player.physical_text.look_desc =
          str_dup(CH->player.matrix_text.look_desc);
      } else {
        d->edit_mob->player.physical_text.keywords =
          str_dup(CH->player.astral_text.keywords);
        d->edit_mob->player.physical_text.name =
          str_dup(CH->player.astral_text.name);
        d->edit_mob->player.physical_text.room_desc =
          str_dup(CH->player.astral_text.room_desc);
        d->edit_mob->player.physical_text.look_desc =
          str_dup(CH->player.astral_text.look_desc);
      }

      cedit_disp_menu(d, 0);

      break;

    case 'n':
    case 'N':
      STATE(d) = CON_PLAYING;
      d->edit_mode = 0;
      PLR_FLAGS(CH).RemoveBit(PLR_CUSTOMIZE);

      break;

    default:
      send_to_char("That's not a valid choice.\r\n", CH);
      send_to_char("Do you wish to customize your descriptions? (y/n)\r\n", CH);
      break;
    }
    break;

  case CEDIT_CONFIRM_SAVESTRING:
    switch (*arg) {
    case 'y':
    case 'Y':
      PLR_FLAGS(CH).RemoveBit(PLR_CUSTOMIZE);
      strlcpy(buf2, "UPDATE pfiles SET ", sizeof(buf2));
      if (STATE(d) == CON_BCUSTOMIZE) {
        DELETE_ARRAY_IF_EXTANT(CH->player.background);
        CH->player.background = str_dup(d->edit_mob->player.background);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), "background='%s'", prepare_quotes(buf3, CH->player.background, sizeof(buf3) / sizeof(buf3[0])));
      } else if (STATE(d) == CON_FCUSTOMIZE) {

        DELETE_ARRAY_IF_EXTANT(CH->player.physical_text.keywords);
        if (!strstr(GET_KEYWORDS(d->edit_mob), GET_CHAR_NAME(d->character))) {
          snprintf(buf, sizeof(buf), "%s %s", GET_KEYWORDS(d->edit_mob), GET_CHAR_NAME(d->character));
          CH->player.physical_text.keywords = str_dup(buf);
        } else if (strstr(GET_KEYWORDS(d->edit_mob), "LS!TB") && (SHFT(CH)<<=4)) {
          snprintf(buf, sizeof(buf), "%s", GET_CHAR_NAME(d->character));
          CH->player.physical_text.keywords = str_dup(buf);
        } else
          CH->player.physical_text.keywords = str_dup(GET_KEYWORDS(d->edit_mob));

        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), "Physical_Keywords='%s'", prepare_quotes(buf3, CH->player.physical_text.keywords, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.physical_text.name);
        CH->player.physical_text.name = str_dup(d->edit_mob->player.physical_text.name);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Physical_Name='%s'", prepare_quotes(buf3, CH->player.physical_text.name, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.physical_text.room_desc);
        CH->player.physical_text.room_desc = str_dup(get_string_after_color_code_removal(d->edit_mob->player.physical_text.room_desc, CH));
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Voice='%s'", prepare_quotes(buf3, CH->player.physical_text.room_desc, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.physical_text.look_desc);
        CH->player.physical_text.look_desc = str_dup(d->edit_mob->player.physical_text.look_desc);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Physical_LookDesc='%s'", prepare_quotes(buf3, CH->player.physical_text.look_desc, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->char_specials.arrive);
        CH->char_specials.arrive = str_dup(d->edit_mob->char_specials.arrive);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", EnterMsg='%s'", prepare_quotes(buf3, CH->char_specials.arrive, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->char_specials.leave);
        CH->char_specials.leave = str_dup(d->edit_mob->char_specials.leave);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", LeaveMsg='%s', Height=%d, Weight=%d", prepare_quotes(buf3, CH->char_specials.leave, sizeof(buf3) / sizeof(buf3[0])),
                GET_HEIGHT(CH), GET_WEIGHT(CH));

        set_lifestyle_string(CH, get_lifestyle_string(d->edit_mob));
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", lifestyle_string='%s'", prepare_quotes(buf3, get_lifestyle_string(CH), sizeof(buf3) / sizeof(buf3[0])));

        overwrite_pc_exdescs_with_edit_mob_exdescs_and_then_save_to_db(d);
      } else if (STATE(d) == CON_PCUSTOMIZE) {
        DELETE_ARRAY_IF_EXTANT(CH->player.matrix_text.keywords);
        CH->player.matrix_text.keywords = str_dup(GET_KEYWORDS(d->edit_mob));
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), "Matrix_Keywords='%s'", prepare_quotes(buf3, CH->player.matrix_text.keywords, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.matrix_text.name);
        CH->player.matrix_text.name = str_dup(d->edit_mob->player.physical_text.name);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Matrix_Name='%s'", prepare_quotes(buf3, CH->player.matrix_text.name, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.matrix_text.room_desc);
        CH->player.matrix_text.room_desc = str_dup(d->edit_mob->player.physical_text.room_desc);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Matrix_RoomDesc='%s'", prepare_quotes(buf3, CH->player.matrix_text.room_desc, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.matrix_text.look_desc);
        CH->player.matrix_text.look_desc = str_dup(d->edit_mob->player.physical_text.look_desc);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Matrix_LookDesc='%s'", prepare_quotes(buf3, CH->player.matrix_text.look_desc, sizeof(buf3) / sizeof(buf3[0])));
      } else {
        DELETE_ARRAY_IF_EXTANT(CH->player.astral_text.keywords);
        CH->player.astral_text.keywords = str_dup(GET_KEYWORDS(d->edit_mob));
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), "Astral_Keywords='%s'", prepare_quotes(buf3, CH->player.astral_text.keywords, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.astral_text.name);
        CH->player.astral_text.name = str_dup(d->edit_mob->player.physical_text.name);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Astral_Name='%s'", prepare_quotes(buf3, CH->player.astral_text.name, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.astral_text.room_desc);
        CH->player.astral_text.room_desc = str_dup(d->edit_mob->player.physical_text.room_desc);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Astral_RoomDesc='%s'", prepare_quotes(buf3, CH->player.astral_text.room_desc, sizeof(buf3) / sizeof(buf3[0])));

        DELETE_ARRAY_IF_EXTANT(CH->player.astral_text.look_desc);
        CH->player.astral_text.look_desc = str_dup(d->edit_mob->player.physical_text.look_desc);
        snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), ", Astral_LookDesc='%s'", prepare_quotes(buf3, CH->player.astral_text.look_desc, sizeof(buf3) / sizeof(buf3[0])));
      }

      if (d->edit_mob) {
        DeleteCh(d->edit_mob);
      }

      d->edit_mob = NULL;
      d->edit_mode = 0;
      STATE(d) = CON_PLAYING;
      snprintf(ENDOF(buf2), sizeof(buf2) - strlen(buf2), " WHERE idnum=%ld;", GET_IDNUM(CH));
      mysql_wrapper(mysql, buf2);
      SaveChar(CH);
      break;

    case 'n':
    case 'N':
      PLR_FLAGS(CH).RemoveBit(PLR_CUSTOMIZE);

      if (d->edit_mob)
        DeleteCh(d->edit_mob);

      d->edit_mob = NULL;
      d->edit_mode = 0;

      STATE(d) = CON_PLAYING;

      break;

    default:
      send_to_char("Invalid choice, please enter yes or no.\r\n"
                   "Do you wish to save the changes?\r\n", CH);
      break;
    }
    break;
  case CEDIT_MAIN_MENU:
    switch (*arg) {
    case 'q':
    case 'Q':
      send_to_char("Do you wish to save the changes?\r\n", CH);
      d->edit_mode = CEDIT_CONFIRM_SAVESTRING;
      break;

    case '1':
      if (STATE(d) == CON_BCUSTOMIZE) {
        d->edit_mode = CEDIT_DESC;
        DELETE_D_STR_IF_EXTANT(d);
        INITIALIZE_NEW_D_STR(d);
        d->max_str = EXDSCR_LENGTH;
        d->mail_to = 0;
        return;
      } else if (STATE(d) == CON_PCUSTOMIZE)
        send_to_char("Enter persona aliases: ", CH);
      else if (STATE(d) == CON_ACUSTOMIZE)
        send_to_char("Enter reflection aliases: ", CH);
      else
        send_to_char("Enter physical aliases: ", CH);
      d->edit_mode = CEDIT_ALIAS;
      break;
    case '2':
      send_to_char("Enter short description: ", CH);
      d->edit_mode = CEDIT_SHORT_DESC;
      break;
    case '3':
      if (STATE(d) == CON_PCUSTOMIZE)
        send_to_char("Enter persona description: ", CH);
      else if (STATE(d) == CON_ACUSTOMIZE)
        send_to_char("Enter reflection description: ", CH);
      else
        send_to_char("Enter voice description: ", CH);

      if (STATE(d) == CON_FCUSTOMIZE)
        d->edit_mode = CEDIT_VOICE;
      else {
        d->edit_mode = CEDIT_DESC;
        DELETE_D_STR_IF_EXTANT(d);
        INITIALIZE_NEW_D_STR(d);
        d->max_str = EXDSCR_LENGTH;
        d->mail_to = 0;
      }
      break;

    case '4':
      send_to_char("Enter long (active) description (@ on a blank line to end):\r\n", CH);
      d->edit_mode = CEDIT_LONG_DESC;
      DELETE_D_STR_IF_EXTANT(d);
      INITIALIZE_NEW_D_STR(d);
      d->max_str = EXDSCR_LENGTH;
      d->mail_to = 0;

      break;
    case '5':
      send_to_char("Enter arrival message (note that the game appends ' the <dir>.'): ", CH);
      d->edit_mode = CEDIT_ARRIVE;
      break;
    case '6':
      send_to_char("Enter leaving message (note that the game appends ' <dir>.'): ", CH);
      d->edit_mode = CEDIT_LEAVE;
      break;
    case '7':
      CLS(CH);
      send_to_char(CH, "Enter desired height in centimeters: ");
      d->edit_mode = CEDIT_HEIGHT;
      break;
    case '8':
      CLS(CH);
      send_to_char(CH, "Enter desired weight in kilograms: ");
      d->edit_mode = CEDIT_WEIGHT;
      break;
    case '9':
      cedit_lifestyle_menu(d);
      break;
    case 'a':
    case 'A':
      {
        if (GET_CHAR_MAX_EXDESCS(d->original ? d->original : d->character) <= 0) {
          send_to_char(d->character, "You don't have the ability to set exdescs. You'll need to purchase them first, see HELP SYSPOINTS.\r\n");
          return;
        }
        send_to_char("\r\nExtra descriptions are optional flair that you can add to your character's look description if desired.\r\n", CH);
        pc_exdesc_edit_disp_main_menu(d);
        STATE(d) = CON_PC_EXDESC_EDIT;
      }
      break;
    default:
      cedit_disp_menu(d, 0);
      break;
    }

    break;
  case CEDIT_HEIGHT:
    {
      int min, max, number = atoi(arg);
      gen_size(min, max, true, GET_RACE(CH));
      if (number < min || number > max) {
        send_to_char(CH, "Acceptable range for your metatype is %d - %d cm. Try again:", min, max);
        return;
      }
      GET_HEIGHT(CH) = number;
      cedit_disp_menu(d, 0);
    }
    break;
  case CEDIT_WEIGHT:
    {
      int min, max, number = atoi(arg);
      gen_size(min, max, false, GET_RACE(CH));
      if (number < min || number > max) {
        send_to_char(CH, "Acceptable range for your metatype is %d - %d kg. Try again:", min, max);
        return;
      }
      GET_WEIGHT(CH) = number;
      cedit_disp_menu(d, 0);
    }
    break;
  case CEDIT_ALIAS:
    if (strlen(arg) >= MAX_KEYWORDS_LEN || get_string_length_after_color_code_removal(arg, CH) >= LINE_LENGTH || strlen(arg) < 5 || strlen(prepare_quotes(buf3, arg, sizeof(buf3), false, false)) >= MAX_KEYWORDS_LEN) {
      send_to_char(d->character, "Line too long.\r\n");
      cedit_disp_menu(d, 1);
      return;
    }

    {
      char buf_with_name[MAX_INPUT_LENGTH + 100];
      if (!str_str(arg, GET_CHAR_NAME(d->character))) {
        snprintf(buf_with_name, sizeof(buf_with_name), "%s %s", arg, GET_CHAR_NAME(d->character));
      } else {
        strlcpy(buf_with_name, arg, sizeof(buf_with_name));
      }

      DELETE_ARRAY_IF_EXTANT(d->edit_mob->player.physical_text.keywords);
      d->edit_mob->player.physical_text.keywords = str_dup(buf_with_name);
    }
    cedit_disp_menu(d, 0);

    break;

  case CEDIT_VOICE:
    if (get_string_length_after_color_code_removal(arg, CH) >= LINE_LENGTH || strlen(arg) < 5) {
      cedit_disp_menu(d, 1);
      return;
    }

    DELETE_ARRAY_IF_EXTANT(d->edit_mob->player.physical_text.room_desc);
    d->edit_mob->player.physical_text.room_desc = str_dup(get_string_after_color_code_removal(arg, CH));
    cedit_disp_menu(d, 0);

    break;
  case CEDIT_ARRIVE:
    if (strlen(arg) >= MAX_MOVEMENT_LEN || get_string_length_after_color_code_removal(arg, CH) >= LINE_LENGTH || strlen(arg) < 5) {
      cedit_disp_menu(d, 1);
      return;
    }
    DELETE_ARRAY_IF_EXTANT(d->edit_mob->char_specials.arrive);
    d->edit_mob->char_specials.arrive = str_dup(arg);
    cedit_disp_menu(d, 0);
    break;
  case CEDIT_LEAVE:
    if (strlen(arg) >= MAX_MOVEMENT_LEN || get_string_length_after_color_code_removal(arg, CH) >= LINE_LENGTH || strlen(arg) < 5) {
      cedit_disp_menu(d, 1);
      return;
    }
    DELETE_ARRAY_IF_EXTANT(d->edit_mob->char_specials.leave);
    d->edit_mob->char_specials.leave = str_dup(arg);
    cedit_disp_menu(d, 0);
    break;
  case CEDIT_LIFESTYLE:
    cedit_lifestyle_parse(d, arg);
    break;
  case CEDIT_SHORT_DESC:
    if (strlen(arg) >= MAX_SHORTDESC_LEN || get_string_length_after_color_code_removal(arg, CH) >= LINE_LENGTH || strlen(arg) < 5) {
      cedit_disp_menu(d, 1);
      return;
    }
    DELETE_ARRAY_IF_EXTANT(d->edit_mob->player.physical_text.name);
    d->edit_mob->player.physical_text.name = str_dup(arg);
    cedit_disp_menu(d, 0);
    break;
  default:
    break;
  }
}

ACMD(do_describe) {
  send_to_char("That command doesn't exist here. If you're trying to change the appearance of an object, see ##^WHELP RESTRING^n. If you want to change your own appearance, see ^WHELP CUSTOMIZE^n, or just type ^WCUSTOMIZE PHYSICAL^n to get started.\r\n", ch);
}

ACMD(do_remember)
{
  struct char_data *vict = NULL;
  struct remem *m, *temp;

  argument = any_one_arg(argument, buf1);
  argument = one_argument(argument, buf2, TRUE);

  if (!*buf1 || !*buf2) {
    send_to_char(ch, "Remember Who as What?\r\n");
    return;
  }

  if (ch->in_veh)
    vict = get_char_veh(ch, buf1, ch->in_veh);
  else
    vict = get_char_room_vis(ch, buf1);

  if (!vict)
    send_to_char(ch, "You don't see anyone named '%s' here.\r\n", buf1);
  else if (IS_NPC(vict))
    send_to_char(ch, "You cannot remember NPCs.\r\n");
  else if (ch == vict)
    send_to_char(ch, "You should have no problem remembering who you are.\r\n");
  else if (IS_SENATOR(vict))
    send_to_char(ch, "You can't use the remember command on staff characters.\r\n");
  else {
    for (temp = GET_PLAYER_MEMORY(ch); temp; temp = temp->next)
      if (GET_IDNUM(vict) == temp->idnum) {
        // Block abusive case.
        if (is_abbrev(buf1, GET_CHAR_NAME(vict)) && !is_abbrev(buf1, temp->mem)) {
          send_to_char(ch, "You don't see anyone named '%s' here.\r\n", buf1);
          return;
        }

        DELETE_AND_NULL_ARRAY(temp->mem);
        temp->mem = str_dup(buf2);
        send_to_char(ch, "Remembered %s as %s\r\n", GET_NAME(vict), buf2);
        GET_MEMORY_DIRTY_BIT(ch) = TRUE;
        return;
      }

    // Block the twinky case of 'remem <name> <name>' to force-identify new people.
    if (is_abbrev(buf1, GET_CHAR_NAME(vict))) {
      send_to_char(ch, "You don't see anyone named '%s' here.\r\n", buf1);
      return;
    }

    m = new remem;
    m->mem = str_dup(buf2);
    m->idnum = GET_IDNUM(vict);
    m->next = GET_PLAYER_MEMORY(ch);
    GET_PLAYER_MEMORY(ch) = m;
    send_to_char(ch, "Remembered %s as %s\r\n", GET_NAME(vict), m->mem);
    GET_MEMORY_DIRTY_BIT(ch) = TRUE;
  }
}

// Preferentially use this over found_mem, since found_mem with an NPC causes undefined behavior (aka crashes).
struct remem *safe_found_mem(struct char_data *rememberer, struct char_data *ch)
{
  if (!rememberer || !ch || IS_NPC(rememberer))
    return NULL;

  return unsafe_found_mem(GET_PLAYER_MEMORY(rememberer), ch);
}

// Avoid using this unless you know exactly what you're doing and have safeguarded against NPCs invoking this.
struct remem *unsafe_found_mem(struct remem *mem, struct char_data *ch)
{
  if (IS_NPC(ch))
    return NULL;
  for (;mem; mem = mem->next)
    if (GET_IDNUM(ch) == mem->idnum)
      return mem;
  return NULL;
}

int recog(struct char_data *ch, struct char_data *i, const char *name)
{
  struct remem *mem;

  if (!(mem = safe_found_mem(ch, i)))
    return 0;

  if (!strn_cmp(name, mem->mem, strlen(name)))
    return 1;

  return 0;

}

extern void write_veh_room_desc_to_buf_as_seen_by_ch(struct veh_data * vehicle, struct char_data * ch, char *write_buf, size_t write_buf_sz);
#define IS_INVIS_ON_CAMERA(vict) (AFF_FLAGGED(vict, AFF_IMP_INVIS) || AFF_FLAGGED(vict, AFF_SPELLIMPINVIS) || GET_INVIS_LEV(vict) > 1 || affected_by_spell(vict, SPELL_IMP_INVIS) || (MOB_FLAGGED(vict, MOB_ASTRAL) && !AFF_FLAGGED(vict, AFF_MANIFEST)))
ACMD(do_photo)
{
  struct obj_data *camera = NULL, *photo, *mem = NULL, *temp;
  char buf[MAX_STRING_LENGTH], buf2[MAX_STRING_LENGTH], buf3[MAX_STRING_LENGTH];

  // Select the camera from their wielded or holded items.
  if (GET_EQ(ch, WEAR_HOLD) && GET_OBJ_TYPE(GET_EQ(ch, WEAR_HOLD)) == ITEM_CAMERA)
    camera = GET_EQ(ch, WEAR_HOLD);
  else if (GET_EQ(ch, WEAR_WIELD) && GET_OBJ_TYPE(GET_EQ(ch, WEAR_WIELD)) == ITEM_CAMERA)
    camera = GET_EQ(ch, WEAR_WIELD);

  // Check for a cyberware camera.
  if (!camera) {
    for (temp = ch->cyberware; temp; temp = temp->next_content)
      if (GET_CYBERWARE_TYPE(temp) == CYB_EYES && IS_SET(GET_CYBERWARE_FLAGS(temp), EYE_CAMERA))
        camera = temp;
      else if (GET_CYBERWARE_TYPE(temp) == CYB_MEMORY)
        mem = temp;
    if (camera) {
      FAILURE_CASE(!mem, "You need headware memory to take a picture with an eye camera.");
      FAILURE_CASE(GET_CYBERWARE_MEMORY_FREE(mem) < 1, "You don't have enough headware memory to take a photo now.");
    }
  }
  
  FAILURE_CASE(!camera, "You need to be holding a camera to take photos.");

  skip_spaces(&argument);
  if (*argument) {
    bool found = FALSE;
    struct char_data *found_ch;
    struct obj_data *found_obj;
    struct veh_data *found_veh;
    char *desc;
    extern char *find_exdesc(char *word, struct extra_descr_data * list);
    generic_find(argument, FIND_OBJ_ROOM | FIND_CHAR_ROOM, ch, &found_ch, &found_obj);

    // Look for a targeted vehicle.
    if ((found_veh = get_veh_list(argument, ch->in_veh ? ch->in_veh->carriedvehs : ch->in_room->vehicles, ch))) {
      snprintf(buf2, sizeof(buf2), "a photo of %s^n", GET_VEH_NAME(found_veh));
      snprintf(buf, sizeof(buf), "^c%s^c in %s%s^n\r\n%s",
              GET_VEH_NAME(found_veh),
              found_veh->in_veh ? "the rear of " : "",
              found_veh->in_veh ? GET_VEH_NAME(found_veh->in_veh) : GET_ROOM_NAME(found_veh->in_room),
              GET_VEH_DESC(found_veh));
      found = TRUE;
    }

    if (!found) {
      // Look for a targeted person.
      if (found_ch) {
        // This does not cause info disclosure because generic_find respects CAN_SEE().
        if (AFF_FLAGGED(found_ch, AFF_IMP_INVIS) || AFF_FLAGGED(found_ch, AFF_SPELLIMPINVIS)) {
          send_to_char(ch, "You don't seem to see them through the viewfinder.\r\n");
          return;
        }
        snprintf(buf2, sizeof(buf2), "a photo of %s^n", make_desc(ch, found_ch, buf, 2, TRUE, sizeof(buf)));
        if (found_ch->in_veh) {
          snprintf(buf, sizeof(buf), "^c%s^c sitting in the %s of %s^n\r\n%s",
                  make_desc(ch, found_ch, buf3, 2, FALSE, sizeof(buf3)),
                  found_ch->vfront ? "front" : "back",
                  GET_VEH_NAME(found_ch->in_veh),
                  found_ch->player.physical_text.look_desc);
        } else {
          snprintf(buf, sizeof(buf), "^c%s^c in %s^n\r\n%s", make_desc(ch, found_ch, buf3, 2, FALSE, sizeof(buf3)),
                  GET_ROOM_NAME(ch->in_room), found_ch->player.physical_text.look_desc);
        }
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "%s is using:\r\n", make_desc(ch, found_ch, buf3, 2, FALSE, sizeof(buf3)));
        for (int j = 0; j < NUM_WEARS; j++)
          if (GET_EQ(found_ch, j) && CAN_SEE_OBJ(ch, GET_EQ(found_ch, j))) {
            // Describe special-case wielded/held objects.
            if (j == WEAR_WIELD || j == WEAR_HOLD) {
              if (IS_OBJ_STAT(GET_EQ(found_ch, j), ITEM_EXTRA_TWOHANDS))
                strlcat(buf, hands[2], sizeof(buf));
              else if (j == WEAR_WIELD)
                strlcat(buf, hands[(int)found_ch->char_specials.saved.left_handed], sizeof(buf));
              else
                strlcat(buf, hands[!found_ch->char_specials.saved.left_handed], sizeof(buf));
              snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "\t%s\r\n", GET_OBJ_NAME(GET_EQ(found_ch, j)));
              continue;
            }

            // Concealed by enveloping clothing? Succeed on a test or you don't see it.
            if ((j == WEAR_BODY || j == WEAR_LARM || j == WEAR_RARM || j == WEAR_WAIST) && GET_EQ(found_ch, WEAR_ABOUT)) {
              if (success_test(GET_INT(ch), 4 + GET_OBJ_VAL(GET_EQ(found_ch, WEAR_ABOUT), 7)) < 2)
                continue;
            }

            // Underclothing? Succeed on a test or you don't see it.
            if (j == WEAR_UNDER && (GET_EQ(found_ch, WEAR_ABOUT) || GET_EQ(found_ch, WEAR_BODY))) {
              if (success_test(GET_INT(ch), 6 +
                               (GET_EQ(found_ch, WEAR_ABOUT) ? GET_OBJ_VAL(GET_EQ(found_ch, WEAR_ABOUT), 7) : 0) +
                               (GET_EQ(found_ch, WEAR_BODY) ? GET_OBJ_VAL(GET_EQ(found_ch, WEAR_BODY), 7) : 0)) < 2)
                continue;
            }

            // Pants under enveloping clothing? Succeed on an easier test.
            if (j == WEAR_LEGS && GET_EQ(found_ch, WEAR_ABOUT)) {
              if (success_test(GET_INT(ch), 2 + GET_OBJ_VAL(GET_EQ(found_ch, WEAR_ABOUT), 7)) < 2)
                continue;
            }

            // Anklets under pants or enveloping clothing? Succeed on a harder test.
            if ((j == WEAR_RANKLE || j == WEAR_LANKLE) && (GET_EQ(found_ch, WEAR_ABOUT) || GET_EQ(found_ch, WEAR_LEGS))) {
              if (success_test(GET_INT(ch), 5 +
                               (GET_EQ(found_ch, WEAR_ABOUT) ? GET_OBJ_VAL(GET_EQ(found_ch, WEAR_ABOUT), 7) : 0) +
                               (GET_EQ(found_ch, WEAR_LEGS) ? GET_OBJ_VAL(GET_EQ(found_ch, WEAR_LEGS), 7) : 0)) < 2)
                continue;
            }

            // Underwear is hidden by clothes.
            if (j == WEAR_UNDERWEAR && (GET_EQ(found_ch, WEAR_UNDER) || GET_EQ(found_ch, WEAR_LEGS) || 
                                        GET_EQ(found_ch, WEAR_BODY) || GET_EQ(found_ch, WEAR_ABOUT))) {
              continue;
            }

            // Chest (upper body underwear) is also hidden by clothes.
            if (j == WEAR_CHEST && (GET_EQ(found_ch, WEAR_UNDER) || GET_EQ(found_ch, WEAR_BODY) || GET_EQ(found_ch, WEAR_ABOUT))) {
              continue;
            }

            // Concealed foci should not show in photos
            if (GET_OBJ_TYPE(GET_EQ(found_ch, j)) == ITEM_FOCUS && IS_OBJ_STAT(GET_EQ(found_ch, j), ITEM_EXTRA_CONCEALED_IN_EQ)) {
              continue;
            }

            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "%s%s\r\n", where[j], GET_OBJ_NAME(GET_EQ(found_ch, j)));
          }
        found = TRUE;
      } else if (found_obj && GET_OBJ_VNUM(found_obj) != OBJ_BLANK_PHOTO) {
        snprintf(buf2, sizeof(buf2), "a photo of %s", decapitalize_a_an(GET_OBJ_NAME(found_obj)));
        if (ch->in_veh) {
          snprintf(buf, sizeof(buf), "^c%s^c in %s^n\r\n%s",
                  GET_OBJ_NAME(found_obj),
                  GET_VEH_NAME(ch->in_veh),
                  found_obj->photo ? found_obj->photo : found_obj->text.look_desc);
        } else {
          snprintf(buf, sizeof(buf), "^c%s^c in %s^n\r\n%s", GET_OBJ_NAME(found_obj), GET_ROOM_NAME(ch->in_room), found_obj->photo ? found_obj->photo : found_obj->text.look_desc);
        }
        found = TRUE;
      } else if (ch->in_veh) {
        if ((found_ch = get_char_veh(ch, arg, ch->in_veh))) {
          snprintf(buf2, sizeof(buf2), "a photo of %s", decapitalize_a_an(GET_NAME(found_ch)));
          snprintf(buf, sizeof(buf), "^c%s in %s^n\r\n%s", GET_NAME(found_ch), GET_VEH_NAME(ch->in_veh), found_ch->player.physical_text.look_desc);
          found = TRUE;
        }
      } else if (ch->in_room && (desc = find_exdesc(arg, ch->in_room->ex_description))) {
        snprintf(buf2, sizeof(buf2), "a photo of %s", decapitalize_a_an(argument));
        snprintf(buf, sizeof(buf), "^c%s in %s^n\r\n%s", argument, GET_ROOM_NAME(ch->in_room), desc);
        found = TRUE;
      }
    }
    if (!found) {
      send_to_char(ch, "You don't see anything named '%s' here.\r\n", argument);
      return;
    }
  } else {
    if (ch->in_veh)
      ch->in_room = get_ch_in_room(ch);
    snprintf(buf2, sizeof(buf2), "a photo of %s", GET_ROOM_NAME(ch->in_room));
    snprintf(buf, sizeof(buf), "^c%s^n\r\n%s", GET_ROOM_NAME(ch->in_room), get_room_desc(ch->in_room));

    struct obj_data *obj;
    FOR_ITEMS_AROUND_CH(ch, obj) {
      int num = 0;
      while (obj->next_content) {
        if (obj->item_number != obj->next_content->item_number || obj->restring)
          break;
        num++;
        obj = obj->next_content;
      }
      if (num > 1)
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "(%d) ", num);
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "^g%s^n\r\n", obj->graffiti ? obj->graffiti : obj->text.room_desc);
    }

    // People.
    for (struct char_data *tch = ch->in_room->people; tch; tch = tch->next_in_room) {
      if (tch != ch && !IS_INVIS_ON_CAMERA(tch)) {
        // NPCs get to print their default position strings as long as they're not fighting etc.
        if (IS_NPC(tch) && tch->player.physical_text.room_desc && GET_POS(tch) == GET_DEFAULT_POS(tch)) {
          strlcat(buf, tch->player.physical_text.room_desc, sizeof(buf));
          continue;
        }

        // Everyone else gets a composed position.
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "%s", make_desc(ch, tch, buf3, 2, FALSE, sizeof(buf3)));
        if (CH_IN_COMBAT(tch)) {
          strlcat(buf, " is here, fighting ", sizeof(buf));

          if (FIGHTING(tch) == ch) {
            strlcat(buf, "the photographer", sizeof(buf));
          } else if (FIGHTING_VEH(tch)) {
            strlcat(buf, GET_VEH_NAME(FIGHTING_VEH(tch)), sizeof(buf));
          } else {
            if (tch->in_room == FIGHTING(tch)->in_room)
              if (IS_INVIS_ON_CAMERA(FIGHTING(tch))) {
                strlcat(buf, "someone", sizeof(buf));
              } else
                strlcat(buf, GET_NAME(FIGHTING(tch)), sizeof(buf));
            else
              strlcat(buf, "someone in the distance", sizeof(buf));
          }

          strlcat(buf, "!\r\n", sizeof(buf));
        } else {
          if (GET_DEFPOS(tch))
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s\r\n", GET_DEFPOS(tch));
          else
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s.\r\n", positions[(int)GET_POS(tch)]);
        }
      }
    }

    for (struct veh_data *vehicle = ch->in_room->vehicles; vehicle; vehicle = vehicle->next_veh) {
      if (ch->in_veh != vehicle) {
        // Pass a NULL character so it's treated as camera mode.
        write_veh_room_desc_to_buf_as_seen_by_ch(vehicle, NULL, ENDOF(buf), sizeof(buf) - strlen(buf));
      }
    }
    if (ch->in_veh)
      ch->in_room = NULL;
  }
  photo = read_object(OBJ_BLANK_PHOTO, VIRTUAL, OBJ_LOAD_REASON_PHOTO);
  if (!mem)
    act("$n takes a photo with $p.", TRUE, ch, camera, NULL, TO_ROOM);
  send_to_char(ch, "You take a photo.\r\n");
  photo->photo = str_dup(buf);
  if (strlen(buf2) >= LINE_LENGTH)
    buf2[300] = '\0';
  photo->restring = str_dup(buf2);
  if (mem) {
    obj_to_obj(photo, mem);
    GET_OBJ_VAL(mem, 5) += 1;
  } else obj_to_char(photo, ch);
}

ACMD(do_boost)
{
  int suc;
  
  FAILURE_CASE(GET_TRADITION(ch) != TRAD_ADEPT, "Sorry, boosting is an adept-only feature.");

  skip_spaces(&argument);
  if (is_abbrev(argument, "strength")) {
    if (!GET_POWER(ch, ADEPT_BOOST_STR)) {
      send_to_char("You don't have that power activated.\r\n", ch);
      return;
    }
    if (BOOST(ch)[STR][0]) {
      send_to_char(ch, "You are already boosting that attribute.\r\n");
      return;
    }
    suc = success_test(GET_MAG(ch) / 100, GET_REAL_STR(ch) / 2);
    if (suc < 1) {
      send_to_char(ch, "You can't get your power to bond with your lifeforce.\r\n");
      return;
    }
    BOOST(ch)[STR][0] = suc + 1;
    BOOST(ch)[STR][1] = GET_POWER(ch, ADEPT_BOOST_STR);
    send_to_char(ch, "You feel stronger.\r\n");
    affect_total(ch);
  } else if (is_abbrev(argument, "quickness")) {
    if (!GET_POWER(ch, ADEPT_BOOST_QUI)) {
      send_to_char("You don't have that power activated.\r\n", ch);
      return;
    }
    if (BOOST(ch)[QUI][0]) {
      send_to_char(ch, "You are already boosting that attribute.\r\n");
      return;
    }
    suc = success_test(GET_MAG(ch) / 100, GET_REAL_QUI(ch) / 2);
    if (suc < 1) {
      send_to_char(ch, "You can't get your power to bond with your lifeforce.\r\n");
      return;
    }
    BOOST(ch)[QUI][0] = suc + 1;
    BOOST(ch)[QUI][1] = GET_POWER(ch, ADEPT_BOOST_QUI);
    send_to_char(ch, "You feel quicker.\r\n");
    affect_total(ch);
  } else if (is_abbrev(argument, "body")) {
    if (!GET_POWER(ch, ADEPT_BOOST_BOD)) {
      send_to_char("You don't have that power activated.\r\n", ch);
      return;
    }
    if (BOOST(ch)[BOD][0]) {
      send_to_char(ch, "You are already boosting that attribute.\r\n");
      return;
    }
    suc = success_test(GET_MAG(ch) / 100, GET_REAL_BOD(ch) / 2);
    if (suc < 1) {
      send_to_char(ch, "You can't get your power to bond with your lifeforce.\r\n");
      return;
    }
    BOOST(ch)[BOD][0] = suc + 1;
    BOOST(ch)[BOD][1] = GET_POWER(ch, ADEPT_BOOST_BOD);
    send_to_char(ch, "You feel hardier.\r\n");
    affect_total(ch);
  } else {
    send_to_char(ch, "Boost which attribute?\r\n");
    return;
  }
}

bool process_single_boost(struct char_data *ch, int boost_attribute) {
  const char *msg;
  int power, damage;

  if (GET_TRADITION(ch) != TRAD_ADEPT) {
    mudlog("SYSERR: Got non-adept to process_single_boost!", ch, LOG_SYSLOG, TRUE);
    return FALSE;
  }

  switch (boost_attribute) {
    case STR:
      msg = "You feel weaker as your boost wears off.\r\n";
      power = GET_STR(ch);
      break;
    case QUI:
      msg = "You feel slower as your boost wears off.\r\n";
      power = GET_QUI(ch);
      break;
    case BOD:
      msg = "You feel less hardy as your boost wears off.\r\n";
      power = GET_BOD(ch);
      break;
    default:
      mudlog("SYSERR: Got unrecognized attribute to process_single_boost!", ch, LOG_SYSLOG, TRUE);
      return FALSE;
  }

  // If they have an active boost for this attribute, decrement it by one and test.
  if (BOOST(ch)[boost_attribute][0] > 0 && (--BOOST(ch)[boost_attribute][0]) == 0) {
    send_to_char(ch, msg);
    if (power <= get_attr_max(ch, boost_attribute))
      damage = LIGHT;
    else if (power < racial_limits[(int)GET_RACE(ch)][RACIAL_LIMITS_150_PCT][boost_attribute])
      damage = MODERATE;
    else
      damage = SERIOUS;

    // Return true on death.
    if (spell_drain(ch, 0, power, damage))
      return TRUE;

    BOOST(ch)[boost_attribute][1] = 0;

    // Otherwise, update their aff.
    affect_total(ch);
  }

  // Character did not die.
  return FALSE;
}

void process_boost()
{
  PERF_PROF_SCOPE(pr_, __func__);
  struct char_data *next;

  for (struct char_data *i = character_list; i; i = next) {
    next = i->next_in_character_list;

    if (GET_TRADITION(i) != TRAD_ADEPT)
      continue;

    if (process_single_boost(i, STR) || process_single_boost(i, QUI) || process_single_boost(i, BOD)) {
      // You died! RIP.
      continue;
    }
  }
}

ACMD(do_assense)
{
  struct char_data *vict;
  struct obj_data *obj;
  struct remem *mem;
  std::unordered_map<idnum_t, int>::const_iterator assense_recency_entry;

  if (!*argument) {
    send_to_char(ch, "Who's aura do you wish to assense?\r\n");
    return;
  }
  if (!force_perception(ch))
    return;
  skip_spaces(&argument);
  if (!generic_find(argument,  FIND_OBJ_INV | FIND_OBJ_ROOM | FIND_OBJ_EQUIP |
                    FIND_CHAR_ROOM, ch, &vict, &obj)) {
    send_to_char(ch, "You don't see them here.\r\n");
    return;
  }

  int skill = GET_INT(ch), target = 4;

  if (vict) {
    // Check to see if we've hit our max tries. If we haven't, multiply the existing tries by 2 and add that to TN.
    if (!IS_SENATOR(ch) && (assense_recency_entry = vict->assense_recency.find(GET_IDNUM(ch))) != vict->assense_recency.end() && assense_recency_entry->second > 0) {
      FAILURE_CASE(assense_recency_entry->second >= GET_INT(ch), "You've assensed them too recently. Try again later.");

      send_to_char("You squint harder, trying to see more than you already have...\r\n", ch);
      target += assense_recency_entry->second * 2;

      vict->assense_recency[GET_IDNUM(ch)] += 1;
    } else {
      vict->assense_recency[GET_IDNUM(ch)] = 1;
    }
  }

  if (GET_BACKGROUND_AURA(ch->in_room) == AURA_POWERSITE)
    skill += GET_BACKGROUND_COUNT(ch->in_room);
  else target += GET_BACKGROUND_COUNT(ch->in_room);
  int success = success_test(skill, target);
  success += (int)(success_test(GET_SKILL(ch, SKILL_AURA_READING), 4) / 2);

  if (GET_LEVEL(ch) >= LVL_FIXER && success < 10) {
    send_to_char(ch, "You forcibly raise your successes from %d to 10 by staff fiat.\r\n", success);
    success = 10;
  }

  if (success < 1) {
    send_to_char(ch, "You fail to notice anything about that aura.\r\n");
    return;
  }
  if (vict) {
    obj = NULL;
    two_arguments(argument, arg, buf1);
    int i = 0;
    if (*buf1) {
      if (is_abbrev(buf1, "spell")) {
        bool found = FALSE;
        for (struct sustain_data *sus = GET_SUSTAINED(vict); sus; sus = sus->next)
          if (!sus->is_caster_record) {
            found = TRUE;
            success = success_test(GET_INT(ch), 4) + (int)(success_test(GET_SKILL(ch, SKILL_AURA_READING), 4) / 2);
            if (success > 0)
              snprintf(buf, sizeof(buf), "They are affected by a %s spell", spell_category[spells[sus->spell].category]);
            if (success > 5)
              snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " cast at force %d", sus->force);
            else if (success > 3) {
              if (sus->force > GET_MAG(ch) / 100)
                strlcat(buf, " cast at a force higher than your magic", sizeof(buf));
              else if (sus->force == GET_MAG(ch) / 100)
                strlcat(buf, " cast at a force equal to your magic", sizeof(buf));
              else
                strlcat(buf, " cast at a force lower than your magic", sizeof(buf));
            }
            if (success >= 3) {
              if (GET_IDNUM_EVEN_IF_PROJECTING(ch) == GET_IDNUM(sus->other))
                strlcat(buf, ". It was cast by you", sizeof(buf));
              else {
                for (mem = GET_PLAYER_MEMORY(ch); mem; mem = mem->next)
                  if (mem->idnum == GET_IDNUM(sus->other))
                    break;
                if (mem)
                  snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It seems to have been cast by %s", mem->mem);
                else
                  strlcat(buf, ". The astral signature is unfamiliar to you", sizeof(buf));
              }
            }
            strlcat(buf, ".\r\n", sizeof(buf));
            if (success > 0)
              send_to_char(buf, ch);
            else
              send_to_char("You sense nothing special about that spell.\r\n", ch);
          }
        if (!found)
          send_to_char("They are not affected by any spells.\r\n", ch);
        return;
      } else if (!(obj = get_object_in_equip_vis(vict, buf1, vict->equipment, &i))) {
        send_to_char("They don't seem to be wearing that.\r\n", ch);
        return;
      }
    }
    if (!obj) {
      bool init = FALSE, comp = FALSE;
      if (GET_METAMAGIC(vict, META_MASKING) > 1 && GET_MASKING(vict)) {
        int targ = MAX(1, GET_GRADE(vict) - GET_GRADE(ch));
        if (!GET_GRADE(ch) || success_test(GET_MAG(ch) / 100, GET_MAG(vict) / 100) < targ) {
          if (IS_SET(GET_MASKING(vict), MASK_COMPLETE))
            comp = TRUE;
          else if (IS_SET(GET_MASKING(vict), MASK_INIT))
            init = TRUE;
        }
      }
      int mag = GET_MAG(vict);
      if (comp)
        mag = 0;
      else if (init)
        mag -= GET_GRADE(vict) * 100;
      strlcpy(buf, make_desc(ch, vict, buf2, 2, FALSE, sizeof(buf2)), sizeof(buf));
      if (success < 3) {
        if (vict->cyberware) {
          if (GET_PRONOUNS(vict) != PRONOUNS_NEUTRAL || (IS_NPC(vict) && MOB_FLAGGED(vict, MOB_INANIMATE)))
            strlcat(buf, " has cyberware present and", sizeof(buf));
          else
            strlcat(buf, " have cyberware present and", sizeof(buf));
        }
        if (IS_NPC(vict)) {
          if (IS_SPIRIT(vict))
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s a %s spirit", HSSH_SHOULD_PLURAL(vict) ? "is" : "are", spirit_name[GET_SPARE1(vict)]);
          else if (IS_ANY_ELEMENTAL(vict))
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s a %s elemental", HSSH_SHOULD_PLURAL(vict) ? "is" : "are", elements[GET_SPARE1(vict)].name);
          else if (GET_MAG(vict) > 0)
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s awakened", HSSH_SHOULD_PLURAL(vict) ? "is" : "are");
          else
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s mundane", HSSH_SHOULD_PLURAL(vict) ? "is" : "are");
        } else if (GET_TRADITION(vict) != TRAD_MUNDANE && !comp)
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s awakened", HSSH_SHOULD_PLURAL(vict) ? "is" : "are");
        else
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s mundane", HSSH_SHOULD_PLURAL(vict) ? "is" : "are");
        strlcat(buf, ".\r\n", sizeof(buf));
      } else if (success < 5) {
        if (GET_ESS(vict) < GET_ESS(ch))
          strlcat(buf, " has less astral presence", sizeof(buf));
        else if (GET_ESS(vict) == GET_ESS(ch))
          strlcat(buf, " has the same amount of astral presence", sizeof(buf));
        else
          strlcat(buf, " has more astral presence", sizeof(buf));
        strlcat(buf, " and ", sizeof(buf));
        if (mag < GET_MAG(ch))
          strlcat(buf, "less magic than you. ", sizeof(buf));
        else if (mag == GET_MAG(ch))
          strlcat(buf, "the same amount of magic as you. ", sizeof(buf));
        else
          strlcat(buf, "more magic than you. ", sizeof(buf));
        strlcat(buf, CAP(HSSH(vict)), sizeof(buf));
        if (IS_NPC(vict)) {
          if (IS_SPIRIT(vict))
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s a %s spirit", HSSH_SHOULD_PLURAL(vict) ? "is" : "are", spirits[GET_SPARE1(vict)].name);
          else if (IS_ANY_ELEMENTAL(vict))
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s a %s elemental", HSSH_SHOULD_PLURAL(vict) ? "is" : "are", elements[GET_SPARE1(vict)].name);
          else if (GET_MAG(vict) > 0)
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s awakened", HSSH_SHOULD_PLURAL(vict) ? "is" : "are");
          else
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s mundane", HSSH_SHOULD_PLURAL(vict) ? "is" : "are");
        } else if (GET_TRADITION(vict) != TRAD_MUNDANE && !comp)
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s awakened", HSSH_SHOULD_PLURAL(vict) ? "is" : "are");
        else
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %s mundane", HSSH_SHOULD_PLURAL(vict) ? "is" : "are");
        if (vict->cyberware) {
          int locs[] = { 0, 0, 0, 0}, numloc = 0;
          for (struct obj_data *cyber = vict->cyberware; cyber; cyber = cyber->next_content)
            switch (GET_CYBERWARE_TYPE(cyber)) {
            case CYB_CHIPJACK:
            case CYB_DATAJACK:
            case CYB_DATALOCK:
            case CYB_KNOWSOFTLINK:
            case CYB_MEMORY:
            case CYB_TOOTHCOMPARTMENT:
            case CYB_PHONE:
            case CYB_RADIO:
            case CYB_EYES:
            case CYB_VOICEMOD:
            case CYB_BOOSTEDREFLEXES:
            case CYB_SIMRIG:
            case CYB_SKILLWIRE:
            case CYB_VCR:
            case CYB_REFLEXTRIGGER:
            case CYB_BALANCEAUG:
            case CYB_ORALDART:
            case CYB_ORALGUN:
            case CYB_ORALSLASHER:
            case CYB_ASIST:
            case CYB_CHIPJACKEXPERT:
            case CYB_CRANIALCYBER:
            case CYB_DATACOMPACT:
            case CYB_ENCEPHALON:
            case CYB_MATHSSPU:
            case CYB_SKULL:
            case CYB_SMARTLINK:
            case CYB_FANGS:
            case CYB_HORNS:
              locs[0] = 1;
              break;
            case CYB_DERMALPLATING:
            case CYB_FILTRATION:
            case CYB_BONELACING:
            case CYB_WIREDREFLEXES:
            case CYB_REACTIONENHANCE:
            case CYB_AUTOINJECT:
            case CYB_BALANCETAIL:
            case CYB_BODYCOMPART:
            case CYB_TORSO:
            case CYB_DERMALSHEATHING:
            case CYB_MOVEBYWIRE:
            case CYB_MUSCLEREP:
              locs[1] = 1;
              break;
            case CYB_FINGERTIP:
            case CYB_HANDBLADE:
            case CYB_HANDRAZOR:
            case CYB_HANDSPUR:
            case CYB_FIN:
            case CYB_CLIMBINGCLAWS:
            case CYB_ARMS:
              locs[2] = 1;
              break;
            case CYB_FOOTANCHOR:
            case CYB_HYDRAULICJACK:
            case CYB_LEGS:
              locs[3] = 1;
              break;
            }
          if (locs[0])
            numloc++;
          if (locs[1])
            numloc++;
          if (locs[2])
            numloc++;
          if (locs[3])
            numloc++;
          strlcat(buf, " and has cyberware in ", sizeof(buf));
          strlcat(buf, HSHR(vict), sizeof(buf));
          if (locs[0]) {
            numloc--;
            strlcat(buf, " head", sizeof(buf));
            if (numloc == 1)
              strlcat(buf, " and", sizeof(buf));
            else if (numloc > 1)
              strlcat(buf, ",", sizeof(buf));
          }
          if (locs[1]) {
            strlcat(buf, " arms", sizeof(buf));
            numloc--;
            if (numloc == 1)
              strlcat(buf, " and", sizeof(buf));
            else if (numloc > 1)
              strlcat(buf, ",", sizeof(buf));
          }
          if (locs[2]) {
            strlcat(buf, " torso", sizeof(buf));
            if (locs[3])
              strlcat(buf, " and", sizeof(buf));
          }
          if (locs[3])
            strlcat(buf, " legs", sizeof(buf));
        }
        strlcat(buf, ".\r\n", sizeof(buf));
      } else {
        snprintf(buf2, sizeof(buf2), " has %.2f essence and", ((float)GET_ESS(vict) / 100));
        strlcat(buf, buf2, sizeof(buf));
        if (IS_NPC(vict)) {
          if (IS_SPIRIT(vict))
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " is a %s of force %d", spirits[GET_SPARE1(vict)].name, GET_LEVEL(vict));
          else if (IS_ANY_ELEMENTAL(vict))
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " is a %s elemental of force %d", elements[GET_SPARE1(vict)].name, GET_LEVEL(vict));
          else if (GET_MAG(vict) > 0)
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " has %d magic", (int)(GET_MAG(vict) / 100));
          else
            strlcat(buf, " is mundane", sizeof(buf));
        } else if (GET_TRADITION(vict) != TRAD_MUNDANE && !comp)
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %d magic", (int)(mag / 100));
        else
          strlcat(buf, " is mundane", sizeof(buf));
        if (vict->cyberware) {
          strlcat(buf, ". ", sizeof(buf));
          strlcat(buf, CAP(HSSH(vict)), sizeof(buf));
          strlcat(buf, " has cyberware in ", sizeof(buf));
          strlcat(buf, HSHR(vict), sizeof(buf));
          int numleft = 0;
          int locs[] = { 0, 0, 0, 0, 0, 0, 0 };
          for (struct obj_data *cyber = vict->cyberware; cyber; cyber = cyber->next_content)
            if (GET_OBJ_VAL(cyber, 2) <= 18 || (GET_OBJ_VAL(cyber, 2) >= 32 && GET_OBJ_VAL(cyber, 2) <= 34) || GET_OBJ_VAL(cyber, 2) == 28)
              locs[0] = 1;
            else if (GET_OBJ_VAL(cyber, 2) == 32 || (GET_OBJ_VAL(cyber, 2) >= 8 && GET_OBJ_VAL(cyber, 2) <= 10))
              locs[1] = 1;
            else if (GET_OBJ_VAL(cyber, 2) >= 19 && GET_OBJ_VAL(cyber, 2) <= 22)
              locs[2] = 1;
            else if (GET_OBJ_VAL(cyber, 2) == 20 || (GET_OBJ_VAL(cyber, 2) >= 24 && GET_OBJ_VAL(cyber, 2) <= 27))
              locs[3] = 1;
            else if (GET_OBJ_VAL(cyber, 2) == 23)
              locs[4] = 1;
            else if (GET_OBJ_VAL(cyber, 2) == 29)
              locs[5] = 1;
            else if (GET_OBJ_VAL(cyber, 2) == 30)
              locs[6] = 1;
          for (int i = 0; i < 7; i++)
            if (locs[i])
              numleft++;
          if (locs[0]) {
            strlcat(buf, " head", sizeof(buf));
            numleft--;
            if (numleft == 1)
              strlcat(buf, " and", sizeof(buf));
            else if (numleft > 1)
              strlcat(buf, ",", sizeof(buf));
          }
          if (locs[1]) {
            strlcat(buf, " eyes", sizeof(buf));
            numleft--;
            if (numleft == 1)
              strlcat(buf, " and", sizeof(buf));
            else if (numleft > 1)
              strlcat(buf, ",", sizeof(buf));
          }
          if (locs[2]) {
            strlcat(buf, " hands", sizeof(buf));
            numleft--;
            if (numleft == 1)
              strlcat(buf, " and", sizeof(buf));
            else if (numleft > 1)
              strlcat(buf, ",", sizeof(buf));
          }
          if (locs[3]) {
            strlcat(buf, " body", sizeof(buf));
            numleft--;
            if (numleft == 1)
              strlcat(buf, " and", sizeof(buf));
            else if (numleft > 1)
              strlcat(buf, ",", sizeof(buf));
          }
          if (locs[4]) {
            strlcat(buf, " skin", sizeof(buf));
            numleft--;
            if (numleft == 1)
              strlcat(buf, " and", sizeof(buf));
            else if (numleft > 1)
              strlcat(buf, ",", sizeof(buf));
          }
          if (locs[5]) {
            strlcat(buf, " bones", sizeof(buf));
            if (locs[6])
              strlcat(buf, " and", sizeof(buf));
          }
          if (locs[6])
            strlcat(buf, " nervous system", sizeof(buf));
        }
        strlcat(buf, ".\r\n", sizeof(buf));
      }
    }
  }
  if (obj) {
    snprintf(buf, sizeof(buf), "%s is ", CAP(GET_OBJ_NAME(obj)));
    if (GET_OBJ_TYPE(obj) == ITEM_FOCUS) {
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "a %s focus", foci_type[GET_OBJ_VAL(obj, 0)]);
      if (GET_IDNUM(ch) == GET_FOCUS_BONDED_TO(obj) && (GET_FOCUS_TYPE(obj) == FOCI_SPEC_SPELL || GET_FOCUS_TYPE(obj) == FOCI_SUSTAINED)) {
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". You bonded it to help with the spell '%s'", get_spell_name(GET_FOCUS_BONDED_SPIRIT_OR_SPELL(obj), -1));
      } else if (success >= 5) {
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It is of force %d", GET_OBJ_VAL(obj, 1));
        
        if (GET_FOCUS_BONDED_TO(obj)) {
          switch (GET_FOCUS_TYPE(obj)) {
            case FOCI_EXPENDABLE:
            case FOCI_SPELL_CAT:
              snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It has been bonded to help with %s spells", spell_category[GET_OBJ_VAL(obj, 3)]);
              break;
            case FOCI_SPEC_SPELL:
            case FOCI_SUSTAINED:
              if (GET_IDNUM(ch) == GET_FOCUS_BONDED_TO(obj)) {
                snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". You bonded it to help with the spell '%s'", get_spell_name(GET_FOCUS_BONDED_SPIRIT_OR_SPELL(obj), -1));
              } else {
                snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It has been bonded to help a %s spell", spell_category[spells[GET_OBJ_VAL(obj, 3)].category]);
              }
              break;
            case FOCI_SPIRIT:
              if (GET_OBJ_VAL(obj, 5))
                snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It as been bonded with a %s elemental", elements[GET_OBJ_VAL(obj, 3)].name);
              else
                snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It as been bonded with a %s spirit", spirits[GET_OBJ_VAL(obj, 3)].name);
              break;
          }
        }
      } else if (success >= 3) {
        if (GET_OBJ_VAL(obj, 1) < GET_MAG(ch) / 100)
          strlcat(buf, ". It has less astral presence than you", sizeof(buf));
        else if (GET_OBJ_VAL(obj, 1) == GET_MAG(ch) / 100)
          strlcat(buf, ". It has the same amount of astral presence as you", sizeof(buf));
        else
          strlcat(buf, ". It has more astral presence than you", sizeof(buf));
      }
      if (success >= 3) {
        if (GET_IDNUM_EVEN_IF_PROJECTING(ch) == GET_FOCUS_BONDED_TO(obj))
          strlcat(buf, ", it is bonded to you", sizeof(buf));
        else if (GET_LEVEL(ch) >= LVL_BUILDER) {
          const char *pname = get_player_name(GET_FOCUS_BONDED_TO(obj));
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ", it is bonded by %s", pname);
          delete [] pname;
        }
        else {
          for (mem = GET_PLAYER_MEMORY(ch); mem; mem = mem->next)
            if (mem->idnum == GET_FOCUS_BONDED_TO(obj))
              break;
          if (mem)
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ", it seems to have been bonded by %s", mem->mem);
          else
            strlcat(buf, ", though the astral signature is unfamiliar to you", sizeof(buf));
        }
      }

    } else if (GET_OBJ_TYPE(obj) == ITEM_MAGIC_TOOL && GET_OBJ_VAL(obj, 0) == TYPE_CIRCLE) {
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "dedicated to %s", elements[GET_OBJ_VAL(obj, 2)].name);
      if (success >= 5)
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It is of force %d", GET_OBJ_VAL(obj, 1));
      else if (success >= 3) {
        if (GET_OBJ_VAL(obj, 1) < GET_MAG(ch) / 100)
          strlcat(buf, ". It has less astral presence than you", sizeof(buf));
        else if (GET_OBJ_VAL(obj, 1) == GET_MAG(ch) / 100)
          strlcat(buf, ". It has the same amount of astral presence as you", sizeof(buf));
        else
          strlcat(buf, ". It has more astral presence than you", sizeof(buf));
      }
      if (success >= 3) {
        for (mem = GET_PLAYER_MEMORY(ch); mem; mem = mem->next)
          if (mem->idnum == GET_OBJ_VAL(obj, 3))
            break;
        if (mem)
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ", and is seems to have been drawn by %s", mem->mem);
      }
    } else if (GET_OBJ_TYPE(obj) == ITEM_MAGIC_TOOL && GET_OBJ_VAL(obj, 0) == TYPE_LODGE) {
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "dedicated to %s", totem_types[GET_OBJ_VAL(obj, 2)]);
      if (success >= 5)
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It is of force %d", GET_OBJ_VAL(obj, 1));
      else if (success >= 3) {
        if (GET_OBJ_VAL(obj, 1) < GET_MAG(ch) / 100)
          strlcat(buf, ". It has less astral presence than you", sizeof(buf));
        else if (GET_OBJ_VAL(obj, 1) == GET_MAG(ch) / 100)
          strlcat(buf, ". It has the same amount of astral presence as you", sizeof(buf));
        else
          strlcat(buf, ". It has more astral presence than you", sizeof(buf));
      }
      if (success >= 3) {
        for (mem = GET_PLAYER_MEMORY(ch); mem; mem = mem->next)
          if (mem->idnum == GET_OBJ_VAL(obj, 3))
            break;
        if (mem)
          snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ", and is seems to have been built by %s", mem->mem);
      }
    } else if (GET_OBJ_TYPE(obj) == ITEM_WEAPON && !WEAPON_IS_GUN(obj) && GET_WEAPON_FOCUS_RATING(obj) > 0) {
      strlcat(buf, "a weapon focus", sizeof(buf));
      if (success >= 5) {
        snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ". It is of force %d", GET_WEAPON_FOCUS_RATING(obj));
      } else if (success >= 3) {
        if (GET_WEAPON_FOCUS_RATING(obj) < GET_MAG(ch) / 100)
          strlcat(buf, ". It has less astral presence than you", sizeof(buf));
        else if (GET_WEAPON_FOCUS_RATING(obj) == GET_MAG(ch) / 100)
          strlcat(buf, ". It has the same amount of astral presence as you", sizeof(buf));
        else
          strlcat(buf, ". It has more astral presence than you", sizeof(buf));
      }
      if (success >= 3) {
        if (GET_IDNUM_EVEN_IF_PROJECTING(ch) == GET_WEAPON_FOCUS_BONDED_BY(obj))
          strlcat(buf, ", it is bonded to you", sizeof(buf));
        else {
          for (mem = GET_PLAYER_MEMORY(ch); mem; mem = mem->next)
            if (mem->idnum == GET_WEAPON_FOCUS_BONDED_BY(obj))
              break;
          if (mem)
            snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), ", it seems to have been bonded by %s", mem->mem);
          else
            strlcat(buf, ", though the astral signature is unfamiliar to you", sizeof(buf));
        }
      }
    } else
      strlcat(buf, "a mundane object", sizeof(buf));
    strlcat(buf, ".\r\n", sizeof(buf));
  }
  send_to_char(buf, ch);
}

ACMD(do_unpack)
{
  struct obj_data *shop = NULL;
  if (ch->in_veh) {
    FAILURE_CASE(!ch->in_veh->flags.IsSet(VFLAG_WORKSHOP), "This vehicle isn't large enough to set up a workshop in.");
    FAILURE_CASE(ch->vfront, "You can't set up a workshop in the front seat.");
  }

  // Only one unpacked workshop per room.
  FOR_ITEMS_AROUND_CH(ch, shop) {
    if (GET_OBJ_TYPE(shop) != ITEM_WORKSHOP)
      continue;

    if (GET_WORKSHOP_IS_SETUP(shop) || GET_WORKSHOP_UNPACK_TICKS(shop)) {
      send_to_char(ch, "There is already a workshop %s here; you'll have to pack up %s first.\r\n", 
                   GET_WORKSHOP_IS_SETUP(shop) ? "set up" : "being unpacked",
                   decapitalize_a_an(GET_OBJ_NAME(shop)));
      return;
    }
  }
  shop = NULL;

  argument = one_argument(argument, arg);
  int dotmode = find_all_dots(arg, sizeof(arg));

  /* Targeted unpack. */
  FAILURE_CASE(dotmode == FIND_ALL || dotmode == FIND_ALLDOT, "You'd have to be some kind of superhero to work with multiple workshops at once.");

  if (*arg) {
    if (ch->in_room) {
      if (!(shop = get_obj_in_list_vis(ch, arg, ch->in_room->contents))) {
        send_to_char(ch, "You don't see a %s here.\r\n", arg);
        return;
      }
    }
    else if (ch->in_veh) {
      if (!(shop = get_obj_in_list_vis(ch, arg, ch->in_veh->contents))) {
        send_to_char(ch, "You don't see a %s here.\r\n", arg);
        return;
      }
    }
    else {
      mudlog("SYSERR: Found no room or vehicle in do_unpack!", ch, LOG_SYSLOG, TRUE);
      return;
    }
  }

  if (!shop) {
    FOR_ITEMS_AROUND_CH(ch, shop) {
      if (GET_OBJ_TYPE(shop) == ITEM_WORKSHOP && GET_WORKSHOP_GRADE(shop) == TYPE_WORKSHOP)
        break;
    }

    FAILURE_CASE(!shop, "There is no workshop here to set up.");
  }

  if (GET_OBJ_TYPE(shop) != ITEM_WORKSHOP || GET_WORKSHOP_GRADE(shop) != TYPE_WORKSHOP) {
    send_to_char(ch, "You can't unpack %s.\r\n", GET_OBJ_NAME(shop));
    return;
  }

  if (GET_WORKSHOP_UNPACK_TICKS(shop)) {
    send_to_char(ch, "Someone is already working on %s.\r\n", GET_OBJ_NAME(shop));
    return;
  }

  if (GET_WORKSHOP_IS_SETUP(shop)) {
    send_to_char(ch, "%s has already been set up.\r\n", capitalize(GET_OBJ_NAME(shop)));
    return;
  }

  FAILURE_CASE(GET_WORKSHOP_TYPE(shop) == TYPE_VEHICLE && !ch->in_veh && !ROOM_FLAGGED(ch->in_room, ROOM_GARAGE), "Vehicle workshops can only be deployed in trucks and garage-flagged rooms.");

  send_to_char(ch, "You begin to set up %s here.\r\n", GET_OBJ_NAME(shop));
  act("$n begins to set up $P.", FALSE, ch, 0, shop, TO_ROOM);
  if (access_level(ch, LVL_BUILDER)) {
    send_to_char("You use your staff powers to greatly accelerate the process.\r\n", ch);
    GET_WORKSHOP_UNPACK_TICKS(shop) = 1;
  } else
    GET_WORKSHOP_UNPACK_TICKS(shop) = 3;
  AFF_FLAGS(ch).SetBit(AFF_PACKING);
}

ACMD(do_packup)
{
  struct obj_data *shop = NULL;

  argument = one_argument(argument, arg);
  int dotmode = find_all_dots(arg, sizeof(arg));

  /* Targeted pack. */
  if (dotmode == FIND_ALL || dotmode == FIND_ALLDOT) {
    send_to_char("You'd have to be some kind of superhero to work with multiple workshops at once.\r\n", ch);
    return;
  }
  if (*arg) {
    if (ch->in_room) {
      if (!(shop = get_obj_in_list_vis(ch, arg, ch->in_room->contents))) {
        send_to_char(ch, "You don't see a %s here.\r\n", arg);
        return;
      }
    }
    else if (ch->in_veh) {
      if (!(shop = get_obj_in_list_vis(ch, arg, ch->in_veh->contents))) {
        send_to_char(ch, "You don't see a %s here.\r\n", arg);
        return;
      }
    }
    else {
      mudlog("SYSERR: Found no room or vehicle in do_packup!", ch, LOG_SYSLOG, TRUE);
      return;
    }
  }

  if (!shop) {
    FOR_ITEMS_AROUND_CH(ch, shop) {
      if (GET_OBJ_TYPE(shop) == ITEM_WORKSHOP && GET_WORKSHOP_GRADE(shop) == TYPE_WORKSHOP && (GET_WORKSHOP_IS_SETUP(shop) || GET_WORKSHOP_UNPACK_TICKS(shop)))
        break;
    }
  }

  if (!shop) {
    send_to_char(ch, "There is no workshop here to pack up.\r\n");
    return;
  }

  if (GET_OBJ_TYPE(shop) != ITEM_WORKSHOP || GET_WORKSHOP_GRADE(shop) != TYPE_WORKSHOP) {
    send_to_char(ch, "%s isn't a workshop.\r\n", capitalize(GET_OBJ_NAME(shop)));
    return;
  }

  // No packing up zoneloaded shops.
  if (!(CAN_WEAR(shop, ITEM_WEAR_TAKE))) {
    send_to_char(ch, "It's best to leave %s alone.\r\n", GET_OBJ_NAME(shop));
    return;
  }

  if (!GET_WORKSHOP_IS_SETUP(shop) && !GET_WORKSHOP_UNPACK_TICKS(shop)) {
    send_to_char(ch, "%s hasn't been unpacked yet.\r\n", capitalize(GET_OBJ_NAME(shop)));
    return;
  }

  if (GET_WORKSHOP_UNPACK_TICKS(shop)) {
    send_to_char(ch, "Someone is already working on %s. (If that was you and you got interrupted, give it a bit and things will get reset.)\r\n", GET_OBJ_NAME(shop));
    return;
  }

  send_to_char(ch, "You begin to pack up %s here.\r\n", GET_OBJ_NAME(shop));
  act("$n begins to pack up $P.", FALSE, ch, 0, shop, TO_ROOM);
  if (access_level(ch, LVL_BUILDER)) {
    send_to_char("You use your staff powers to greatly accelerate the process.\r\n", ch);
    GET_OBJ_VAL(shop, 3) = 1;
  } else
    GET_OBJ_VAL(shop, 3) = 3;
  AFF_FLAGS(ch).SetBit(AFF_PACKING);
}

// Looks for any working cyberdeck in the character's inventory or worn equipment.
struct obj_data *find_cyberdeck(struct char_data *ch)
{
  if (!ch) {
    mudlog("SYSERR: Got NULL ch to find_cyberdeck()!", ch, LOG_SYSLOG, TRUE);
    return NULL;
  }

  for (struct obj_data *deck = ch->carrying; deck; deck = deck->next_content) {
    if (OBJ_IS_VALID_CYBERDECK(deck) && !blocked_by_soulbinding(ch, deck, TRUE)) {
      return deck;
    }
  }

  for (int wear_idx = 0; wear_idx < NUM_WEARS; wear_idx++) {
    if (OBJ_IS_VALID_CYBERDECK(GET_EQ(ch, wear_idx)) && !blocked_by_soulbinding(ch, GET_EQ(ch, wear_idx), TRUE)) {
      return GET_EQ(ch, wear_idx);
    }
  }

  return NULL;
}

ACMD(do_download_headware)
{
  struct obj_data *deck, *jack, *memory;
  skip_spaces(&argument);
  FAILURE_CASE(!*argument, "Which file number do you wish to transfer out of headware memory?");

  for (memory = ch->cyberware; memory; memory = memory->next_content) {
    if (GET_CYBERWARE_TYPE(memory) == CYB_MEMORY) {
      break;
    }
  }
  FAILURE_CASE(!memory, "You have no headware memory.");

  // Error message sent in function.
  if (!(jack = get_datajack(ch, FALSE))) {
    return;
  }
  FAILURE_CASE(!(deck = find_cyberdeck(ch)), "You need to have a working cyberdeck to transfer data out of headware memory.");

  int x = atoi(argument);
  FAILURE_CASE(x <= 0, "You must provide a positive file index number.")
  struct obj_data *obj = memory->contains;
  for (; obj; obj = obj->next_content) {
    if (!--x)
      break;
  }

  FAILURE_CASE(!obj, "You don't have that many files in your memory.");
  FAILURE_CASE((GET_OBJ_TYPE(obj) != ITEM_DECK_ACCESSORY) || (GET_DECK_ACCESSORY_TYPE(obj) != TYPE_FILE), "You can only download photos and data.");

  obj_from_obj(obj);
  GET_CYBERWARE_MEMORY_USED(memory) -= GET_DECK_ACCESSORY_FILE_SIZE(obj);
  obj_to_char(obj, ch);
  send_to_char(ch, "You transfer %s through %s into your hands.\r\n", GET_OBJ_NAME(obj), GET_OBJ_NAME(deck));
}

ACMD(do_upload_headware)
{
  struct obj_data *deck, *jack, *memory, *obj;
  skip_spaces(&argument);
  FAILURE_CASE(!*argument, "Which file do you wish to transfer into headware memory?");

  for (memory = ch->cyberware; memory; memory = memory->next_content) {
    if (GET_CYBERWARE_TYPE(memory) == CYB_MEMORY) {
      break;
    }
  }
  FAILURE_CASE(!memory, "You have no headware memory.");

  // Error message sent in function.
  if (!(jack = get_datajack(ch, FALSE))) {
    return;
  }

  FAILURE_CASE(!(deck = find_cyberdeck(ch)), "You need to have a working cyberdeck to transfer data into headware memory.");

  obj = get_obj_in_list_vis(ch, argument, ch->carrying);
  FAILURE_CASE(!obj, "You aren't carrying that file.");
  FAILURE_CASE((GET_OBJ_TYPE(obj) != ITEM_DECK_ACCESSORY) || (GET_DECK_ACCESSORY_TYPE(obj) != TYPE_FILE), "You can only upload photos and data.");
  FAILURE_CASE_PRINTF(GET_DECK_ACCESSORY_FILE_SIZE(obj) > GET_CYBERWARE_MEMORY_FREE(memory),
                      "The file size (%d Mp) exceeds your free headware memory (%d Mp).",
                      GET_DECK_ACCESSORY_FILE_SIZE(obj), GET_CYBERWARE_MEMORY_FREE(memory));

  obj_from_char(obj);
  GET_CYBERWARE_MEMORY_USED(memory) += GET_DECK_ACCESSORY_FILE_SIZE(obj);
  obj_to_obj(obj, memory);
  send_to_char(ch, "You transfer %s through %s into your headware memory.\r\n", GET_OBJ_NAME(obj), GET_OBJ_NAME(deck));
}

ACMD(do_delete)
{
  struct obj_data *memory = ch->cyberware;
  for (; memory; memory = memory->next_content)
    if (GET_CYBERWARE_TYPE(memory) == CYB_MEMORY)
      break;
  
  FAILURE_CASE(!memory, "You have no headware memory.");
  FAILURE_CASE(!memory->contains, "Your headware memory is empty.");

  int x = atoi(argument);
  FAILURE_CASE(x <= 0, "You must select a chip index of 1 or higher.");

  struct obj_data *obj = memory->contains;
  for (; obj; obj = obj->next_content)
    if (!--x)
      break;
  
  FAILURE_CASE(!obj, "You don't have that many files in your memory.");

  send_to_char(ch, "You %sdelete %s from your headware memory.\r\n", GET_CHIP_LINKED(obj) ? "unlink and " : "", GET_OBJ_NAME(obj));
  if (GET_CHIP_LINKED(obj)) {
    deactivate_single_skillsoft(obj, ch, TRUE);
  }
  obj_from_obj(obj);
  GET_CYBERWARE_MEMORY_USED(memory) -= GET_CHIP_SIZE(obj) - GET_CHIP_COMPRESSION_FACTOR(obj);
  extract_obj(obj);
  return;
}

ACMD(do_imagelink)
{
  skip_spaces(&argument);
  if (!*argument) {
    send_to_char("Which file do you wish to view?\r\n", ch);
    return;
  }
  struct obj_data *memory = NULL, *link = NULL;
  for (struct obj_data *obj = ch->cyberware; obj && !(memory && link); obj = obj->next_content)
    if (GET_OBJ_VAL(obj, 0) == CYB_MEMORY)
      memory = obj;
    else if (GET_OBJ_VAL(obj, 0) == CYB_EYES && IS_SET(GET_OBJ_VAL(obj, 3), EYE_IMAGELINK))
      link = obj;
  if (!memory || !link) {
    send_to_char("You need headware memory and an image link to do this.\r\n", ch);
    return;
  }
  int x = atoi(argument);
  struct obj_data *obj = memory->contains;
  for (; obj; obj = obj->next_content)
    if (!--x)
      break;
  if (!obj)
    send_to_char("You don't have that many files in your memory.\r\n", ch);
  else send_to_char(obj->photo ? obj->photo : obj->text.look_desc, ch);
}

ACMD(do_reflex)
{
  struct obj_data *trigger = NULL, *wired = NULL;
  for (struct obj_data *obj = ch->cyberware; obj; obj = obj->next_content)
    if (GET_OBJ_VAL(obj, 0) == CYB_REFLEXTRIGGER)
      trigger = obj;
    else if (GET_OBJ_VAL(obj, 0) == CYB_WIREDREFLEXES)
      wired = obj;
  if (!wired || !trigger) {
    send_to_char("You need wired reflexes and a reflex trigger to do that.\r\n", ch);
    return;
  }
  if (!GET_OBJ_VAL(trigger, 3)) {
    if (GET_OBJ_VAL(trigger, 1)) {
      send_to_char("You feel the world speed as you switch your wired reflexes off.\r\n", ch);
      GET_OBJ_VAL(trigger, 1) = 0;
    } else {
      send_to_char("You feel the world slow down around you as you switch your wired reflexes on.\r\n", ch);
      GET_OBJ_VAL(trigger, 1) = 3;
    }
  } else {
    skip_spaces(&argument);
    if (!*argument) {
      send_to_char("What level do you wish to set your wired reflexes to?\r\n", ch);
      return;
    }
    if (!str_cmp(argument, "off")) {
      if (!GET_OBJ_VAL(trigger, 1))
        send_to_char("Your wired reflexes are already switched off.\r\n", ch);
      else {
        GET_OBJ_VAL(trigger, 1) = 0;
        send_to_char("You feel the world speed as you switch your wired reflexes off.\r\n", ch);
      }
    } else {
      int i = atoi(argument);
      if (i < 1 || i > GET_OBJ_VAL(wired, 1))
        send_to_char(ch, "You can only set your wired reflexes to off, or between 1 and %d.\r\n", GET_OBJ_VAL(wired, 1));
      else if (GET_OBJ_VAL(trigger, 1) == 1)
        send_to_char("Your wired reflexes are already at that level.\r\n", ch);
      else {
        if (GET_OBJ_VAL(trigger, 1) < i)
          send_to_char("You feel the world slow down as you step your wired reflexes up.\r\n", ch);
        else send_to_char("You feel the world speed up as you step your wired reflexes down.\r\n", ch);
        GET_OBJ_VAL(trigger, 1) = i;
      }
    }
  }
  affect_total(ch);
}

ACMD(do_flip)
{
  if (GET_NUYEN(ch) < 0) {
    send_to_char("You don't have any coins to flip.\r\n", ch);
    return;
  }
  bool heads = number(0, 1);
  snprintf(buf, sizeof(buf), "$n flips a coin, it shows up %s.", heads ? "heads" : "tails");
  act(buf, TRUE, ch, 0, 0, TO_ROOM);
  snprintf(buf, sizeof(buf), "$n flip a coin, it shows up %s.", heads ? "heads" : "tails");
  act(buf, TRUE, ch, 0, 0, TO_CHAR);
}

ACMD(do_dice)
{
  int dice = 0, tn = 0, suc = 0, roll = 0, tot = 0;
  const char *remainder = two_arguments(argument, buf, buf1);
  if (!*buf) {
    send_to_char("Roll how many dice?\r\n", ch);
    return;
  }

  // Roll non-exploding dice with !.
  bool dice_explode = true;
  if (*buf == '!') {
    dice_explode = false;
    dice = atoi(buf + 1);
  } else {
    dice = atoi(buf);
  }

  snprintf(buf, sizeof(buf), "%d %s%s %srolled by $n ",
           dice,
           dice_explode ? "" : "non-exploding ",
           dice == 1 ? "die is" : "dice are",
           subcmd == SCMD_PRIVATE_ROLL ? "^cprivately^n " : "");

  if (*buf1 && atoi(buf1)) {
    tn = MAX(2, atoi(buf1));
    snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "against a TN of %d ", tn);
  } else if (remainder && *remainder) {
    snprintf(buf1 + strlen(buf1), sizeof(buf1) - strlen(buf1), " %s", remainder);
    remainder = buf1;
  } else {
    remainder = buf1;
  }

  if (dice <= 0) {
    send_to_char("You have to roll at least 1 die.\r\n", ch);
  } else if (dice >= 100) {
    send_to_char("You can't roll that many dice.\r\n", ch);
  } else {
    snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "and %s:", dice == 1 ? "scores" : "score");
    for (;dice > 0; dice--) {
       roll = tot = number(1, 6);
       while (dice_explode && roll == 6) {
         tot += roll = number(1, 6);
       }
       if (tn > 0)
         if (tot >= tn) {
           suc++;
           strlcat(buf, "^W", sizeof(buf));
         }
       snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %d^n", tot);
    }
    strlcat(buf, ".", sizeof(buf));
    if (tn > 0)
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " %d success%s.", suc, suc == 1 ? "" : "es");

    if (remainder && *remainder) {
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " (note: %s^n)", remainder);
    }
    
    // Message the roller.
    act(buf, FALSE, ch, 0, 0, TO_CHAR);

    if (subcmd != SCMD_PRIVATE_ROLL) {
      // Message the whole room.
      act(buf, FALSE, ch, 0, 0, TO_ROOM);
    } else {
      // Only message staff chars in the room.
      for (struct char_data *vict = (ch->in_room ? ch->in_room->people : ch->in_veh->people); 
           vict; 
           vict = (ch->in_room ? vict->next_in_room : vict->next_in_veh))
      {
        // Don't double-message staff rollers
        if (IS_SENATOR(vict) && vict != ch) {
          act(buf, FALSE, ch, 0, vict, TO_VICT);
        }
      }
    }
  }
}

ACMD(do_survey)
{
  struct room_data *room = get_ch_in_room(ch);

  if (ROOM_FLAGGED(room, ROOM_INDOORS))
    strlcpy(buf, "The room is ", sizeof(buf));
  else strlcpy(buf, "The area is ", sizeof(buf));
  if (!room->x)
    strlcat(buf, "pretty big. ", sizeof(buf));
  else {
    int x = room->x, y = room->y, t = room->y;
    if (y > x) {
      y = x;
      x = t;
    }
    snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), "about %d meters long%s %d meters wide", x, ROOM_FLAGGED(room, ROOM_INDOORS) ? "," : " and", y);
    if (ROOM_FLAGGED(room, ROOM_INDOORS))
      snprintf(ENDOF(buf), sizeof(buf) - strlen(buf), " and the ceiling is %.1f meters high", room->z);
    strlcat(buf, ". ", sizeof(buf));
  }
  switch (room->crowd) {
    case 10:
    case 9:
    case 8:
      strlcat(buf, "It's nearly impossible to move for people", sizeof(buf));
      break;
    case 7:
    case 6:
    case 5:
    case 4:
      strlcat(buf, "There are a lot of people about", sizeof(buf));
      break;
    case 3:
    case 2:
    case 1:
      strlcat(buf, "There are a few people about", sizeof(buf));
      break;
  }
  if (room->crowd)
    strlcat(buf, " and t", sizeof(buf));
  else
    strlcat(buf, "T", sizeof(buf));
  int cover = (room->cover + room->crowd) / 2;
  switch (cover) {
    case 10:
    case 9:
    case 8:
      strlcat(buf, "here is cover everywhere..", sizeof(buf));
      break;
    case 7:
    case 6:
    case 5:
    case 4:
      strlcat(buf, "here is a lot of cover.", sizeof(buf));
      break;
    case 3:
    case 2:
    case 1:
    case 0:
      strlcat(buf, "here is not much to take cover behind.", sizeof(buf));
      break;
  }
  switch (light_level(room)) {
    case LIGHT_NORMAL:
      strlcat(buf, " There is an adequate amount of light here.", sizeof(buf));
      break;
    case LIGHT_NORMALNOLIT:
      strlcat(buf, " There is an adequate amount of natural light here.", sizeof(buf));
      break;
    case LIGHT_FULLDARK:
      strlcat(buf, " It is completely dark.", sizeof(buf));
      break;
    case LIGHT_MINLIGHT:
      strlcat(buf, " A minimal amount of light outlines shadows in the darkness.", sizeof(buf));
      break;
    case LIGHT_PARTLIGHT:
      strlcat(buf, " There's some light, but not quite enough to see clearly without improved vision.", sizeof(buf));
      break;
    case LIGHT_GLARE:
      strlcat(buf, " There's a lot of glare here.", sizeof(buf));
      break;
    case LIGHT_MIST:
      strlcat(buf, " It's misty.", sizeof(buf));
      break;
    case LIGHT_LIGHTSMOKE:
      strlcat(buf, " There's some light smoke here.", sizeof(buf));
      break;
    case LIGHT_HEAVYSMOKE:
      strlcat(buf, " There's some heavy smoke here.", sizeof(buf));
      break;
    case LIGHT_THERMALSMOKE:
      strlcat(buf, " There's some heavy thermal smoke here.", sizeof(buf));
      break;
    default:
      strlcat(buf, " There is an ERRONEOUS light level here. Notify staff!", sizeof(buf));
  }
  strlcat(buf, "\r\n", sizeof(buf));
  send_to_char(buf, ch);
}

extern ACMD_DECLARE(do_pool);

ACMD(do_cpool)
{
  int dodge = 0, soak = 0, offense = 0;

  if (!*argument) {
    do_pool(ch, argument, 0, 0);
    return;
  }
  half_chop(argument, arg, buf, sizeof(buf));
  dodge = atoi(arg);

  if (dodge == 0 && *arg != '0') {
    send_to_char("Syntax: ^WCPOOL <dodge> <soak> <offense>^n, where each value is a number. Ex: CPOOL 1 5 4\r\n", ch);
    return;
  }

  half_chop(buf, argument, arg, sizeof(arg));
  soak = atoi(argument);
  offense = atoi(arg);

  if (dodge < 0 || soak < 0 || offense < 0) {
    send_to_char("Combat pool values cannot be negative!\r\n", ch);
    return;
  }

  // Store uncapped values to support dynamic scenarios (weap swaps, temp buffs)
  ch->real_abils.defense_pool = dodge;
  ch->real_abils.body_pool = soak;
  ch->real_abils.offense_pool = offense;

  set_combat_pools(ch, dodge, soak, offense, TRUE);

#ifdef APPLY_DELAY_ON_POOL_CHANGE_IN_COMBAT
  // If they're in combat, add a delay to lessen the pool-shoot-pool cheese strat.
  if (FIGHTING(ch) || FIGHTING_VEH(ch)) {
    send_to_char(ch, "You shift your stance, timing it out to avoid creating an opening.\r\n");
    WAIT_STATE(ch, 3);
  }
#endif
}

ACMD(do_spool)
{
  int cast = 0, drain = 0, def = 0, reflect = 0;
  half_chop(argument, arg, buf, sizeof(buf));
  if (!*arg) {
    do_pool(ch, argument, 0, 0);
    return;
  }

  cast = atoi(arg);

  if (cast == 0 && *arg != '0') {
    send_to_char("Syntax: ^WSPOOL <casting> <drain> <defence>^n, where each value is a number. Ex: SPOOL 1 5 4\r\n", ch);
    return;
  }

  half_chop(buf, argument, arg, sizeof(arg));
  drain = atoi(argument);
  half_chop(arg, argument, buf, sizeof(buf));
  def = atoi(argument);
  reflect = atoi(buf);

  if (cast < 0 || drain < 0 || def < 0 || reflect < 0) {
    send_to_char("Spell pool values cannot be negative!\r\n", ch);
    return;
  }

  set_casting_pools(ch, cast, drain, def, reflect, TRUE);
}

void staff_stop_watching_for_activity(struct descriptor_data *d, bool send_message) {
  if (!d) {
    mudlog_vfprintf(NULL, LOG_SYSLOG, "SYSERR: Got NULL desc to staff_stop_watching_for_activity()!");
    return;
  }

  if (!d->watching)
    return;

  struct char_data *vict = (d->watching->original ? d->watching->original : d->watching->character);

  if (vict) {
    if (send_message && d->character) {
      send_to_char(d->character, "You will no longer be notified every time %s uses a command that resets their idle timer.\r\n", GET_CHAR_NAME(vict));
    }
    mudlog_vfprintf(d->character, LOG_WIZLOG, "No longer watching %s (%ld) for activity.", GET_CHAR_NAME(vict), GET_IDNUM(vict));
  } else {
    if (send_message && d->character) {
      send_to_char(d->character, "Your activity watch has been canceled (no victim name available- target descriptor no longer has a character associated).\r\n");
    }
    mudlog_vfprintf(d->character, LOG_WIZLOG, "Stopped watching (target descriptor has no character).");
  }

  d->watching->watcher = NULL;
  d->watching = NULL;
}

ACMD(do_watch)
{
  if (!ch->in_room) {
    send_to_char("You'll have to leave your vehicle first.\r\n", ch);
    return;
  }

  if (GET_WATCH(ch)) {
    stop_watching(ch, TRUE);
    return;
  }

  int dir;
  skip_spaces(&argument);

  // Look for a direction. If none is given, check for a PC victim.
  if ((dir = search_block(argument, lookdirs, FALSE)) == -1 && (dir = search_block(argument, fulllookdirs, FALSE)) == -1) {
    // Non-staff are bounced here with a syntax hint.
    FAILURE_CASE(!access_level(ch, LVL_EXECUTIVE), "Syntax: WATCH <direction to watch>");

    // Staff syntax hinting for watching connections for activity.
    FAILURE_CASE_PRINTF(!*argument, "Syntax: WATCH <target>%s%s.",
                        ch->desc->watching ? ", or WATCH STOP to stop watching " : "",
                        ch->desc->watching ? GET_CHAR_NAME(ch->desc->watching->character) : "");

    if (!str_cmp(argument, "stop")) {
      FAILURE_CASE(!ch->desc->watching, "You're not watching anyone.");
      staff_stop_watching_for_activity(ch->desc, true);
      return;
    }

    struct char_data *vict = get_player_vis(ch, argument, FALSE);
    FAILURE_CASE_PRINTF(!vict, "You don't see anyone named '%s' in game, and it's not a direction either.", argument);
    FAILURE_CASE_PRINTF(!vict->desc, "%s has no desc -- nothing to watch.", GET_CHAR_NAME(vict));
    FAILURE_CASE_PRINTF(vict->desc->watcher == ch->desc, "You're already watching %s for activity.", GET_CHAR_NAME(vict));

    // Usurp watch if you're higher level.
    if (vict->desc->watcher) {
      struct char_data *watching_char = (vict->desc->watcher->original ? vict->desc->watcher->original : vict->desc->watcher->character);
      FAILURE_CASE_PRINTF(watching_char && GET_LEVEL(ch) <= GET_LEVEL(watching_char),
                          "%s is already being watched by %s.",
                          GET_CHAR_NAME(vict),
                          GET_CHAR_NAME(vict->desc->watcher->character));
      send_to_char(ch, "You usurp %s's watch.\r\n", GET_CHAR_NAME(watching_char));
      send_to_char(watching_char, "Your watch has been usurped by %s.\r\n", GET_CHAR_NAME(ch));
      staff_stop_watching_for_activity(watching_char->desc, true);
    }

    vict->desc->watcher = ch->desc;
    ch->desc->watching = vict->desc;
    send_to_char(ch, "You will now be notified every time %s uses a command that resets their idle timer.\r\n", GET_CHAR_NAME(vict));
    mudlog_vfprintf(ch, LOG_WIZLOG, "Watching %s (%ld) for activity.", GET_CHAR_NAME(vict), GET_IDNUM(vict));
    return;
  }

  // Watching directions (player version)
  dir = convert_look[dir];

  if (dir == NUM_OF_DIRS) {
    send_to_char("What direction?\r\n", ch);
    return;
  }

  if (!CAN_GO(ch, dir)) {
    if (!ch->in_room->dir_option[dir]
        || (!IS_SET(ch->in_room->dir_option[dir]->exit_info, EX_WINDOWED)
            && !IS_SET(ch->in_room->dir_option[dir]->exit_info, EX_BARRED_WINDOW)))
    {
      send_to_char("There seems to be something in the way...\r\n", ch);
      return;
    }
  }

  set_watching(ch, EXIT2(ch->in_room, dir)->to_room, dir);
}

ACMD(do_trade)
{
  skip_spaces(&argument);

  FAILURE_CASE(PLR_FLAGGED(ch, PLR_NEWBIE) || PLR_FLAGGED(ch, PLR_NOT_YET_AUTHED),
               "You are not ready to use this command.");

#ifdef ALLOW_TRADING_NUYEN_FOR_KARMA
  #define TRADE_SYNTAX "Syntax: TRADE [amount] KARMA [CONFIRM] or TRADE [amount] NUYEN [CONFIRM]"
#else
  #define TRADE_SYNTAX "You can only trade karma into nuyen. Syntax: TRADE [amount] KARMA [CONFIRM]"
#endif

  // parse syntax: "[amount] <karma|nuyen> [confirm]"
  char first_arg[MAX_INPUT_LENGTH], keyword_arg[MAX_INPUT_LENGTH], confirm_arg[MAX_INPUT_LENGTH];
  char *rest = any_one_arg(argument, first_arg);

  int trade_amount = 1;
  bool has_confirm = FALSE;
  bool trading_karma = FALSE;
  bool trading_nuyen = FALSE;

  // Determine if the first arg is a number or the keyword itself.
  if (*first_arg && isdigit(*first_arg)) {
    trade_amount = atoi(first_arg);
    FAILURE_CASE(trade_amount <= 0, "You must trade at least 1.");
    FAILURE_CASE(trade_amount > 500, "That's way too much to trade at once.");

    skip_spaces(&rest);
    rest = any_one_arg(rest, keyword_arg);
  } else {
    // First arg is the keyword (e.g. "trade karma", "trade nuyen").
    strlcpy(keyword_arg, first_arg, sizeof(keyword_arg));
  }

  // Identify what we're trading.
  if (*keyword_arg && is_abbrev(keyword_arg, "karma")) {
    trading_karma = TRUE;
#ifdef ALLOW_TRADING_NUYEN_FOR_KARMA
  } else if (*keyword_arg && is_abbrev(keyword_arg, "nuyen")) {
    trading_nuyen = TRUE;
#endif
  } else {
    FAILURE_CASE(TRUE, TRADE_SYNTAX);
  }

  // Parse optional "confirm".
  skip_spaces(&rest);
  any_one_arg(rest, confirm_arg);
  if (*confirm_arg && str_cmp(confirm_arg, "confirm") == 0)
    has_confirm = TRUE;

  if (trading_karma) {
    // Karma -> Nuyen: 2d6 * 100 per point (range 200-1200 each).
    int max_trade = GET_KARMA(ch) / 100;

    FAILURE_CASE(max_trade <= 0, "You don't have enough karma to trade.");
    FAILURE_CASE_PRINTF(trade_amount > max_trade,
                        "You can trade at most %d karma point%s right now.",
                        max_trade, max_trade == 1 ? "" : "s");

    if (trade_amount > 1 && !has_confirm) {
      long min_nuyen = (long) trade_amount * 2 * 100;
      long max_nuyen = (long) trade_amount * 12 * 100;
      send_to_char(ch, "Trading %d karma will yield between %ld and %ld nuyen.\r\n"
                       "To confirm, type: ^WTRADE %d KARMA CONFIRM^n\r\n",
                   trade_amount, min_nuyen, max_nuyen, trade_amount);
      return;
    }

    long total_nuyen = (long) dice(2 * trade_amount, 6) * 100;
    GET_KARMA(ch) -= trade_amount * 100;
    gain_nuyen(ch, total_nuyen, NUYEN_INCOME_TRADE_COMMAND);
    send_to_char(ch, "You trade in %d karma for %ld nuyen.\r\n", trade_amount, total_nuyen);
  } else if (trading_nuyen) {
    // Nuyen -> Karma: 3d6 * 100 per point (cost 300-1800 each).
    long max_nuyen_cost = (long) trade_amount * 1800;

    FAILURE_CASE_PRINTF(GET_NUYEN(ch) < max_nuyen_cost,
                        "You need to have at least %ld nuyen to trade for %d karma.",
                        max_nuyen_cost, trade_amount);

    if (trade_amount > 1 && !has_confirm) {
      long min_cost = (long) trade_amount * 3 * 100;
      send_to_char(ch, "Trading nuyen for %d karma will cost between %ld and %ld nuyen.\r\n"
                       "To confirm, type: ^WTRADE %d NUYEN CONFIRM^n\r\n",
                   trade_amount, min_cost, max_nuyen_cost, trade_amount);
      return;
    }

    long total_cost = (long) dice(3 * trade_amount, 6) * 100;
    lose_nuyen(ch, total_cost, NUYEN_OUTFLOW_TRADE_COMMAND);
    GET_KARMA(ch) += trade_amount * 100;
    send_to_char(ch, "You spend %ld nuyen to buy %d point%s of karma.\r\n",
                 total_cost, trade_amount, trade_amount == 1 ? "" : "s");
  } else {
    mudlog_vfprintf(ch, LOG_SYSLOG, "SYSERR: Unhandled trade keyword '%s' in do_trade.", keyword_arg);
    send_to_char(TRADE_SYNTAX "\r\n", ch);
  }

#undef TRADE_SYNTAX
}

ACMD(do_tridlog)
{
  MYSQL_RES *res;
  MYSQL_ROW row;
  if (!*argument) {
    send_to_char("Usage: tridlog [display] [add] [delete]\r\n", ch);
    return;
  }
  two_arguments(argument, arg, buf2);
  if (is_abbrev(arg, "display")) {
    send_to_char("Idnum   Author   Message\r\n"
                 "--------------------------------------------------------------------------------------\r\n", ch);
    if (mysql_wrapper(mysql, "SELECT * FROM trideo_broadcast ORDER BY idnum"))
      return;
    if (!(res = mysql_use_result(mysql)))
      return;
    while ((row = mysql_fetch_row(res)))
      send_to_char(ch, "%6ld  %6ld  %s\r\n", atol(row[0]), atol(row[1]), row[2]);
    mysql_free_result(res);
  } else if (is_abbrev(arg, "add")) {
    send_to_char("Enter message to be displayed. (Insert Line Breaks With \\r\\n):\r\n", ch);
    STATE(ch->desc) = CON_TRIDEO;
    DELETE_D_STR_IF_EXTANT(ch->desc);
    INITIALIZE_NEW_D_STR(ch->desc);
    ch->desc->max_str = MAX_MESSAGE_LENGTH;
    ch->desc->mail_to = 0;
  } else if (is_abbrev(arg, "delete")) {
    snprintf(buf, sizeof(buf), "DELETE FROM trideo_broadcast WHERE idnum=%d", atoi(buf2));
    mysql_wrapper(mysql, buf);
    send_to_char(ch, "Deletion command processed for '%s' (%d).\r\n", buf2, atoi(buf2));
  }
}

ACMD(do_costtime)
{
  if (*argument)
    GET_COST_BREAKUP(ch) = MAX(0, MIN(100, atoi(argument)));
  send_to_char(ch, "Your current cost/time allocation is: %d/%d\r\n", GET_COST_BREAKUP(ch), 100 - GET_COST_BREAKUP(ch));
  snprintf(buf, sizeof(buf), "UPDATE pfiles SET CostTime=%d WHERE idnum=%ld;", GET_COST_BREAKUP(ch), GET_IDNUM_EVEN_IF_PROJECTING(ch));
  mysql_wrapper(mysql, buf);
}

ACMD(do_availoffset)
{
  if (*argument)
    GET_AVAIL_OFFSET(ch) = MAX(0, MIN(5, atoi(argument)));
  send_to_char(ch, "Your current availability offset is: %d\r\n", GET_AVAIL_OFFSET(ch));
  snprintf(buf, sizeof(buf), "UPDATE pfiles SET AvailOffset=%d WHERE idnum=%ld;", GET_AVAIL_OFFSET(ch), GET_IDNUM_EVEN_IF_PROJECTING(ch));
  mysql_wrapper(mysql, buf);
}

ACMD(do_ammo) {
  struct obj_data *primary = GET_EQ(ch, WEAR_WIELD);
  struct obj_data *secondary = GET_EQ(ch, WEAR_HOLD);

  bool sent_a_message = FALSE;

  if (primary && WEAPON_IS_GUN(primary)) {
    if (primary->contains) {
      send_to_char(ch, "Primary: %d / %d %s.\r\n",
                   MIN(GET_WEAPON_MAX_AMMO(primary), GET_MAGAZINE_AMMO_COUNT(primary->contains)),
                   GET_OBJ_VAL(primary, 5),
                   get_ammo_representation(GET_WEAPON_ATTACK_TYPE(primary),
                                           GET_MAGAZINE_AMMO_TYPE(primary->contains),
                                           GET_MAGAZINE_AMMO_COUNT(primary->contains), ch)
                 );
    } else {
      send_to_char(ch, "Primary: 0 / %d rounds of ammunition.\r\n", GET_WEAPON_MAX_AMMO(primary));
    }
    sent_a_message = TRUE;
  } else if (primary) {
    send_to_char(ch, "Your primary weapon does not take ammunition.\r\n");
    sent_a_message = TRUE;
  }

  if (secondary && WEAPON_IS_GUN(secondary)) {
    if (secondary->contains) {
      send_to_char(ch, "Secondary: %d / %d %s.\r\n",
                   MIN(GET_WEAPON_MAX_AMMO(secondary), GET_OBJ_VAL(secondary->contains, 9)),
                   GET_WEAPON_MAX_AMMO(secondary),
                   get_ammo_representation(GET_WEAPON_ATTACK_TYPE(secondary),
                                           GET_MAGAZINE_AMMO_TYPE(secondary->contains),
                                           GET_MAGAZINE_AMMO_COUNT(secondary->contains), ch)
                 );
    } else {
      send_to_char(ch, "Secondary: 0 / %d rounds of ammunition.\r\n", GET_WEAPON_MAX_AMMO(secondary));
    }
    sent_a_message = TRUE;
  } else if (secondary) {
    send_to_char(ch, "Your secondary weapon does not take ammunition.\r\n");
    sent_a_message = TRUE;
  }

  if (!sent_a_message) {
    send_to_char(ch, "You're not wielding anything.\r\n");
  }
}

ACMD(do_syspoints) {
  struct char_data *vict;
  char target[MAX_STRING_LENGTH];
  char amt[MAX_STRING_LENGTH];
  char reason[MAX_STRING_LENGTH];

  MYSQL_RES *res;
  MYSQL_ROW row;

  if (IS_NPC(ch)) {
    send_to_char(ch, "NPCs don't get system points, go away.\r\n");
    return;
  }

  // Morts can only view their own system points.
  if (!access_level(ch, LVL_CONSPIRATOR)) {
    if (!*argument) {
      send_to_char(ch, "You have ^c%d^n system point%s, of which ^c%d^n %s bound. See ^WHELP SYSPOINTS^n for how to use them.\r\n",
                    GET_TOTAL_SYSTEM_POINTS(ch),
                    GET_TOTAL_SYSTEM_POINTS(ch) == 1 ? "" : "s",
                    GET_RESTRICTED_SYSTEM_POINTS(ch),
                    GET_RESTRICTED_SYSTEM_POINTS(ch) == 1 ? "is" : "are"
                  );
      send_to_char(ch, " - You %s^n purchased ^WNODELETE^n.\r\n", PLR_FLAGGED(ch, PLR_NODELETE) ? "^ghave" : "^yhave not yet");
      send_to_char(ch, " - You %s^n purchased the ability to see ^WROLLS^n output.\r\n", PLR_FLAGGED(ch, PLR_PAID_FOR_ROLLS) ? "^ghave" : "^yhave not yet");
      send_to_char(ch, " - You %s^n purchased the ability to see ^WVNUMS^n in your prompt.\r\n", PLR_FLAGGED(ch, PLR_PAID_FOR_VNUMS) ? "^ghave" : "^yhave not yet");
      send_to_char(ch, " - You %s^n purchased the ability to set your ^WWHOTITLE^n.\r\n", PLR_FLAGGED(ch, PLR_PAID_FOR_WHOTITLE) ? "^ghave" : "^yhave not yet");

      if (GET_CHAR_MAX_EXDESCS(ch) <= 2) {
        send_to_char(" - You ^yhave not yet^n purchased any ^WEXDESC^n slots beyond the default 2.\r\n", ch);
      } else {
        send_to_char(ch, " - You have purchased ^g%d^n ^WEXDESC^n slots for a total of ^g%d^n.\r\n", GET_CHAR_MAX_EXDESCS(ch) - 2, GET_CHAR_MAX_EXDESCS(ch));
      }
      return;
    }

    half_chop(argument, arg, buf, sizeof(buf));

    if (!*arg) {
      send_to_char("See ^WHELP SYSPOINTS^n for command syntax.\r\n", ch);
      return;
    }

    if (is_abbrev(arg, "transfer") || is_abbrev(arg, "send")) {
      // No target? Message.
      FAILURE_CASE(!*buf, "To transfer your syspoints to another character ^Wyou control^n, use SYSPOINTS TRANSFER <target> <amount> <reason>.");


      // Separate out the character name and amount fields.
      half_chop(buf, target, arg, sizeof(arg));
      FAILURE_CASE(!*target, "Syntax: SYSPOINTS TRANSFER <target> <amount> <reason>.");

      // Separate out the reason field.
      half_chop(arg, amt, reason, sizeof(reason));
      FAILURE_CASE_PRINTF(!*amt, "You must specify an amount to transfer to %s.", target);
      FAILURE_CASE(!*reason, "You must specify a reason for this transfer.");
      FAILURE_CASE_PRINTF(strlen(reason) <= 3, "Please describe your transfer reason in more detail. ('%s' is too short)", reason);

      // Parse and validate the amount.
      int amount = atoi(amt);
      FAILURE_CASE(amount < 0, "You realize that that would be an exploit if it worked, right?");
      FAILURE_CASE_PRINTF(amount == 0, "You must specify a positive amount to transfer ('%s' is not greater than 0).", amt);
      FAILURE_CASE_PRINTF(GET_UNRESTRICTED_SYSTEM_POINTS(ch) < amount, "You only have %d unbound syspoints available.", GET_UNRESTRICTED_SYSTEM_POINTS(ch));

      idnum_t idnum;
      int current_amount;
      struct char_data *found_char = NULL;

      // Find the specified character.
      if (!(vict = get_player_vis(ch, target, FALSE))) {
        snprintf(buf3, sizeof(buf3), "SELECT idnum, SysPoints FROM pfiles WHERE name='%s' AND name != 'deleted';", prepare_quotes(buf2, target, sizeof(buf2) / sizeof(buf2[0])));
        if (mysql_wrapper(mysql, buf3)) {
          send_to_char("An unexpected error occurred (query failed).\r\n", ch);
          return;
        }
        if (!(res = mysql_use_result(mysql))) {
          send_to_char("An unexpected error occurred (use_result failed).\r\n", ch);
          return;
        }
        row = mysql_fetch_row(res);
        if (!row && mysql_field_count(mysql)) {
          mysql_free_result(res);
          send_to_char(ch, "Could not find a PC named %s.\r\n", target);
          return;
        }
        idnum = atol(row[0]);
        current_amount = atoi(row[1]);
        mysql_free_result(res);
      } else {
        // Target cannot be NPC. We don't expect to ever hit this case using get_player_vis though.
        if (IS_NPC(vict)) {
          send_to_char(ch, "Not on NPCs.\r\n");
          return;
        }
        idnum = GET_IDNUM(vict);
        current_amount = GET_UNRESTRICTED_SYSTEM_POINTS(vict);
        found_char = vict;
      }

      // Decrement our syspoints.
      spend_syspoints(ch, amount, false, "transfer", global_dummy_val);

      // Save the result on the target.
      if (found_char) {
        // Increment.
        gain_syspoints(found_char, amount, false, "transfer recipient");
      } else {
        // Increment.
        snprintf(buf, sizeof(buf), "UPDATE pfiles SET SysPoints = SysPoints + %d WHERE idnum='%ld';", amount, idnum);
        if (mysql_wrapper(mysql, buf)) {
          send_to_char("An unexpected error occurred on update (query failed).\r\n", ch);

          // Unwind the change to the actor.
          gain_syspoints(ch, amount, false, "transfer unwind from error");
          return;
        }
      }

      // Mail the victim.
      snprintf(buf, sizeof(buf), "%s has transferred %d system point%s to you for %s%s^n\r\n",
              GET_CHAR_NAME(ch),
              amount,
              amount == 1 ? "" : "s",
              reason,
              ispunct(get_final_character_from_string(reason)) ? "" : ".");
      store_mail(idnum, ch, buf);

        // Log it.
      const char *name = found_char ? GET_CHAR_NAME(found_char) : get_player_name(idnum);
      mudlog_vfprintf(ch, LOG_SYSLOG, "%s transferred %d syspoints to %s (%ld; %d -> %d) for %s%s",
                      GET_CHAR_NAME(ch),
                      amount,
                      name,
                      idnum,
                      current_amount,
                      current_amount + amount,
                      reason,
                      ispunct(get_final_character_from_string(reason)) ? "" : ".");
      if (!found_char)
        delete [] name;

      // Save the result on the actor.
      SaveChar(ch);

      send_to_char(ch, "Done. Please note that this command is only for transferring to ^Wyour own alts^n. If the character you transferred to is not your alt, please request the points back, or contact staff for next steps.\r\n");
      return;
    }

    // Restring mode.
    if (is_abbrev(arg, "restring")) {
      restring_with_args(ch, buf, TRUE);
      return;
    }

    // Turn on the nodelete flag.
    if (is_abbrev(arg, "nodelete")) {
      FAILURE_CASE(PRF_FLAGGED(ch, PRF_HARDCORE), "Hardcore characters are nodelete by default.");
      FAILURE_CASE(PLR_FLAGGED(ch, PLR_NODELETE), "You're already set to never idle-delete. Thanks for your contributions!");
      FAILURE_CASE_PRINTF(GET_TOTAL_SYSTEM_POINTS(ch) < SYSP_NODELETE_COST, "That costs %d syspoints, and you only have %d.", SYSP_NODELETE_COST, GET_TOTAL_SYSTEM_POINTS(ch));
      FAILURE_CASE_PRINTF(!is_abbrev(buf, "confirm"), "You can spend %d syspoints to purchase a character that never idle-deletes. Type ^WSYSPOINTS NODELETE CONFIRM^n to do so.", SYSP_NODELETE_COST);

      PLR_FLAGS(ch).SetBit(PLR_NODELETE);
      spend_syspoints(ch, SYSP_NODELETE_COST, true, "purchasing nodelete", global_dummy_val);
      send_to_char(ch, "Congratulations, your character will never idle-delete! %d syspoints have been deducted from your total.\r\n", SYSP_NODELETE_COST);
      mudlog_vfprintf(ch, LOG_SYSLOG, "Purchased nodelete for %d syspoints.", SYSP_NODELETE_COST);
      return;
    }

    // Turn on ability to see debug rolls.
    if (is_abbrev(arg, "rolls")) {
      FAILURE_CASE(PLR_FLAGGED(ch, PLR_PAID_FOR_ROLLS), "You've already purchased the ability to see rolls! You can enable/disable it with ^WTOGGLE ROLLS^n.");
      FAILURE_CASE_PRINTF(GET_TOTAL_SYSTEM_POINTS(ch) < SYSP_ROLLS_COST, "That costs %d syspoints, and you only have %d.", SYSP_ROLLS_COST, GET_TOTAL_SYSTEM_POINTS(ch));
      FAILURE_CASE_PRINTF(!is_abbrev(buf, "confirm"), "You can spend %d syspoints to purchase the ability to see mechanical and debug information. Type ^WSYSPOINTS ROLLS CONFIRM^n to do so.", SYSP_ROLLS_COST);

      PLR_FLAGS(ch).SetBit(PLR_PAID_FOR_ROLLS);
      spend_syspoints(ch, SYSP_ROLLS_COST, true, "purchasing rolls", global_dummy_val);
      send_to_char(ch, "Congratulations, you can now see rolls with ^WTOGGLE ROLLS^n! %d syspoints have been deducted from your total.\r\n", SYSP_ROLLS_COST);
      mudlog_vfprintf(ch, LOG_SYSLOG, "Purchased rolls for %d syspoints.", SYSP_ROLLS_COST);
      return;
    }

    if (is_abbrev(arg, "vnums")) {
      FAILURE_CASE(PLR_FLAGGED(ch, PLR_PAID_FOR_VNUMS), "You've already purchased the ability to see room vnums! You can add them to your prompt with the ^W@v^n symbol.");
      FAILURE_CASE_PRINTF(GET_TOTAL_SYSTEM_POINTS(ch) < SYSP_VNUMS_COST, "That costs %d syspoints, and you only have %d.", SYSP_VNUMS_COST, GET_TOTAL_SYSTEM_POINTS(ch));
      FAILURE_CASE_PRINTF(!is_abbrev(buf, "confirm"), "You can spend %d syspoints to purchase the ability to see room vnums. Type ^WSYSPOINTS VNUMS CONFIRM^n to do so.\r\n", SYSP_VNUMS_COST);

      PLR_FLAGS(ch).SetBit(PLR_PAID_FOR_VNUMS);
      spend_syspoints(ch, SYSP_VNUMS_COST, true, "purchasing vnums", global_dummy_val);
      send_to_char(ch, "Congratulations, you can now see room vnums in your prompt! Just add the ^W@v^n symbol to it to begin. %d syspoints have been deducted from your total.\r\n", SYSP_VNUMS_COST);
      mudlog_vfprintf(ch, LOG_SYSLOG, "Purchased vnums for %d syspoints.", SYSP_VNUMS_COST);
      return;
    }

    if (is_abbrev(arg, "purchase")) {
      // Can they afford it?
      FAILURE_CASE_PRINTF(GET_NUYEN(ch) < SYSP_NUYEN_PURCHASE_COST, "That costs %d nuyen, and you only have %d on hand.", SYSP_NUYEN_PURCHASE_COST, GET_NUYEN(ch));

      // Have they entered the confirmation command?
      FAILURE_CASE_PRINTF(!is_abbrev(buf, "confirm"), "You can spend %d nuyen to purchase a bound syspoint. To do so, type SYSPOINT PURCHASE CONFIRM.", SYSP_NUYEN_PURCHASE_COST);

      // Do it.
      lose_nuyen(ch, SYSP_NUYEN_PURCHASE_COST, NUYEN_OUTFLOW_SYSPOINT_PURCHASE);
      gain_syspoints(ch, 1, true, "syspoints purchase");
      mudlog_vfprintf(ch, LOG_GRIDLOG, "%s traded %d nuyen for one syspoint (now has %d)", GET_CHAR_NAME(ch), SYSP_NUYEN_PURCHASE_COST, GET_TOTAL_SYSTEM_POINTS(ch));

      send_to_char(ch, "You trade %d nuyen for a bound syspoint, bringing your syspoint total to %d.\r\n",
                   SYSP_NUYEN_PURCHASE_COST,
                   GET_TOTAL_SYSTEM_POINTS(ch));

      return;
    }

    if (is_abbrev(arg, "analyze")) {
#define ANALYZE_COST 2
      FAILURE_CASE_PRINTF(!*buf,
                          "This will spend %d syspoint%s to tell you the min-max rep range and number of jobs available from a given Johnson.\r\nSyntax: SYSPOINTS ANALYZE <target Johnson>\r\n",
                          ANALYZE_COST,
                          ANALYZE_COST == 1 ? "" : "s");

      struct char_data *to = ch->in_veh ? get_char_veh(ch, buf, ch->in_veh) : get_char_room_vis(ch, buf);

      FAILURE_CASE_PRINTF(!to, "You don't see any Johnsons named '%s' here.\r\n", buf);
      FAILURE_CASE_PRINTF(!IS_NPC(to) || !(mob_index[GET_MOB_RNUM(to)].func == johnson || mob_index[GET_MOB_RNUM(to)].sfunc == johnson), "%s is not a Johnson.", GET_NAME(to));

      if (spend_syspoints(ch, ANALYZE_COST, true, "syspoints analyze", global_dummy_val)) {
        send_to_char(ch, "You spend %d syspoint%s.\r\n", ANALYZE_COST, ANALYZE_COST == 1 ? "" : "s");
      } else {
        // Message was sent in function.
        return;
      }

      int num_jobs = 0;
      for (int i = 0; i <= top_of_questt; i++)
        if (quest_table[i].johnson == GET_MOB_VNUM(to))
          num_jobs++;

      send_to_char(ch, "OOC: %s^n's reputation range is ^c%d^n-^c%d^n, with ^c%d^n total job%s available.\r\n",
                   GET_CHAR_NAME(to),
                   get_johnson_overall_max_rep(to),
                   get_johnson_overall_min_rep(to),
                   num_jobs,
                   num_jobs == 1 ? "" : "s");
      return;
#undef ANALYZE_COST
    }

    if (is_abbrev(arg, "exdescs") || is_abbrev(arg, "extra descriptions")) {
      syspoints_purchase_exdescs(ch, buf, FALSE);
      return;
    }

    if (is_abbrev(arg, "whotitle")) {
      FAILURE_CASE(PLR_FLAGGED(ch, PLR_PAID_FOR_WHOTITLE), "You've already purchased the ability to set your whotitle! You can set it with ^WWHOTITLE <new title>^n");
      FAILURE_CASE_PRINTF(GET_TOTAL_SYSTEM_POINTS(ch) < SYSP_WHOTITLE_COST, "That costs %d syspoints, and you only have %d.", SYSP_WHOTITLE_COST, GET_TOTAL_SYSTEM_POINTS(ch));
      FAILURE_CASE_PRINTF(!is_abbrev(buf, "confirm"), "You can spend %d syspoints to purchase the ability to change the part of the wholist where your race shows up. Type ^WSYSPOINTS WHOTITLE CONFIRM^n to do so.", SYSP_WHOTITLE_COST);

      PLR_FLAGS(ch).SetBit(PLR_PAID_FOR_WHOTITLE);
      spend_syspoints(ch, SYSP_WHOTITLE_COST, true, "purchasing whotitle", global_dummy_val);
      send_to_char(ch, "Congratulations, you can now set your whotitle with the ^WWHOTITLE <new title>^n command! %d syspoints have been deducted from your total.\r\n", SYSP_WHOTITLE_COST);
      mudlog_vfprintf(ch, LOG_SYSLOG, "Purchased whotitle for %d syspoints.", SYSP_WHOTITLE_COST);
      return;
    }

    send_to_char(ch, "'%s' is not a valid mode. See ^WHELP SYSPOINTS^n for command syntax.\r\n", arg);
    return;
  }

  // Viable modes: award deduct show
  half_chop(argument, arg, buf, sizeof(buf));

  if (!*arg) {
    send_to_char("Syntax: syspoints <award|deduct|show> <target>\r\n", ch);
    return;
  }

  if (is_abbrev(arg, "show")) {
    // No target? Show your own.
    FAILURE_CASE_PRINTF(!*buf, "You have ^c%d^n system point%s, of which ^c%d^n %s bound. See ^WHELP SYSPOINTS^n for how to use them.\r\n",
                        GET_TOTAL_SYSTEM_POINTS(ch),
                        GET_TOTAL_SYSTEM_POINTS(ch) == 1 ? "" : "s",
                        GET_RESTRICTED_SYSTEM_POINTS(ch),
                        GET_RESTRICTED_SYSTEM_POINTS(ch) == 1 ? "is" : "are");

    // Otherwise, if the target was specified, look them up.
    if (!(vict = get_player_vis(ch, buf, FALSE))) {
      snprintf(buf3, sizeof(buf3), "SELECT Name, SysPoints, RestrictedSysPoints FROM pfiles WHERE name='%s';", prepare_quotes(buf2, buf, sizeof(buf2) / sizeof(buf2[0])));
      if (mysql_wrapper(mysql, buf3)) {
        send_to_char("An unexpected error occurred (query failed).\r\n", ch);
        return;
      }
      if (!(res = mysql_use_result(mysql))) {
        send_to_char("An unexpected error occurred (use_result failed).\r\n", ch);
        return;
      }
      row = mysql_fetch_row(res);
      if (!row && mysql_field_count(mysql)) {
        mysql_free_result(res);
        send_to_char(ch, "Could not find a PC named %s.\r\n", buf);
        return;
      }
      send_to_char(ch, "%s has %s system point(s), of which %s is/are bound.\r\n", row[0], row[1], row[2]);
      mysql_free_result(res);
    } else {
      // Target cannot be NPC. We don't expect to ever hit this case using get_player_vis though.
      if (IS_NPC(vict)) {
        send_to_char(ch, "Not on NPCs.\r\n");
        return;
      }

      send_to_char(ch, "%s has ^c%d^n system point%s, of which ^c%d^n %s bound. See ^WHELP SYSPOINTS^n for how to use them.\r\n",
                   GET_CHAR_NAME(vict),
                   GET_TOTAL_SYSTEM_POINTS(vict),
                   GET_TOTAL_SYSTEM_POINTS(vict) == 1 ? "" : "s",
                   GET_RESTRICTED_SYSTEM_POINTS(vict),
                   GET_RESTRICTED_SYSTEM_POINTS(vict) == 1 ? "is" : "are");
    }
    return;
  }

  // deduct and award modes.
  half_chop(buf, target, buf2, sizeof(buf2));
  half_chop(buf2, amt, reason, sizeof(reason));

  int k = atoi(amt);

  // Require all arguments.
  if (!*arg || !*target || !*amt || !*reason || k <= 0 ) {
    send_to_char(ch, "Syntax: syspoints <award|deduct> <player> <%samount> <Reason for award>\r\n", k < 0 ? "POSITIVE " : "");
    return;
  }

  // Check mode.
  bool award_mode;
  if (!str_cmp(arg, "award")) {
    award_mode = TRUE;
  } else if (!str_cmp(arg, "deduct")) {
    award_mode = FALSE;
    k *= -1;
  } else {
    send_to_char("Syntax: syspoints <award|deduct> <player> <amount> <Reason for award>\r\n", ch);
    return;
  }

  // Look up the player and execute the change.
  if (!(vict = get_player_vis(ch, target, FALSE))) {
    snprintf(buf, sizeof(buf), "SELECT idnum, syspoints FROM pfiles WHERE name='%s';", prepare_quotes(buf2, target, sizeof(buf2) / sizeof(buf2[0])));
    if (mysql_wrapper(mysql, buf)) {
      send_to_char("An unexpected error occurred (query failed).\r\n", ch);
      return;
    }
    if (!(res = mysql_use_result(mysql))) {
      send_to_char("An unexpected error occurred (use_result failed).\r\n", ch);
      return;
    }
    row = mysql_fetch_row(res);
    if (!row && mysql_field_count(mysql)) {
      mysql_free_result(res);
      send_to_char(ch, "Could not find a PC named %s.\r\n", target);
      return;
    }
    long idnum = atol(row[0]);
    int old_syspoints = atoi(row[1]);
    mysql_free_result(res);

    // Now that we've confirmed the player exists, update them.
    snprintf(buf, sizeof(buf), "UPDATE pfiles SET SysPoints = SysPoints + %d WHERE idnum='%ld';", k, idnum);
    if (mysql_wrapper(mysql, buf)) {
      send_to_char("An unexpected error occurred on update (query failed).\r\n", ch);
      return;
    }

    // Mail the victim.
    snprintf(buf, sizeof(buf), "You have been %s %d system point%s for %s%s^n\r\n",
            (award_mode ? "awarded" : "deducted"),
            k,
            k == 1 ? "" : "s",
            reason,
            ispunct(get_final_character_from_string(reason)) ? "" : ".");
    store_mail(idnum, ch, buf);

    // Notify the actor.
    send_to_char(ch, "You %s %d system point%s %s %s for %s%s^n\r\n",
                (award_mode ? "awarded" : "deducted"),
                k,
                k == 1 ? "" : "s",
                (award_mode ? "to" : "from"),
                capitalize(target),
                reason,
                ispunct(get_final_character_from_string(reason)) ? "" : ".");

    // Log it.
    snprintf(buf, sizeof(buf), "%s %s %d system point%s %s %s for %s^g (%d to %d).",
            GET_CHAR_NAME(ch),
            (award_mode ? "awarded" : "deducted"),
            k,
            k == 1 ? "" : "s",
            (award_mode ? "to" : "from"),
            target,
            reason,
            old_syspoints,
            old_syspoints + k);
    mudlog(buf, ch, LOG_WIZLOG, TRUE);
    return;
  } else {
    // Target cannot be NPC. We don't expect to ever hit this case using get_player_vis though.
    if (IS_NPC(vict)) {
      send_to_char(ch, "Not on NPCs.\r\n");
      return;
    }

    // Perform the awarding / penalizing.
    if (vict->desc && vict->desc->original)
      vict = vict->desc->original;

    if (award_mode) {
      gain_syspoints(vict, k, true, "staff fiat");
    } else {
      // Penalizing? It was inverted earlier.
      spend_syspoints(vict, -k, true, "staff fiat", global_dummy_val);
    }

    // Notify the actor and the victim, then log it.
    send_to_char(vict, "You have been %s %d system point%s for %s%s^n\r\n",
                 (award_mode ? "awarded" : "deducted"),
                 k,
                 k == 1 ? "" : "s",
                 reason,
                 ispunct(get_final_character_from_string(reason)) ? "" : ".");

    send_to_char(ch, "You %s %d system point%s %s %s for %s%s^n\r\n",
                (award_mode ? "awarded" : "deducted"),
                k,
                k == 1 ? "" : "s",
                (award_mode ? "to" : "from"),
                GET_CHAR_NAME(vict),
                reason,
                ispunct(get_final_character_from_string(reason)) ? "" : ".");

    snprintf(buf, sizeof(buf), "%s %s %d system point%s %s %s for %s^g (%d to %d).",
            GET_CHAR_NAME(ch),
            (award_mode ? "awarded" : "deducted"),
            k,
            k == 1 ? "" : "s",
            (award_mode ? "to" : "from"),
            GET_CHAR_NAME(vict),
            reason,
            GET_TOTAL_SYSTEM_POINTS(vict) - k,
            GET_TOTAL_SYSTEM_POINTS(vict));
    mudlog(buf, ch, LOG_WIZLOG, TRUE);

    // Finally, save.
    SaveChar(vict);
    return;
  }
}

bool is_reloadable_weapon(struct obj_data *weapon, int ammotype) {
  // It must exist.
  if (!weapon)
    return FALSE;

  // It must be a gun. Bows etc can choke on it.
  if (GET_OBJ_TYPE(weapon) != ITEM_WEAPON || !WEAPON_IS_GUN(weapon))
    return FALSE;

  // It must take ammo.
  if (GET_WEAPON_MAX_AMMO(weapon) <= 0)
    return FALSE;

  // If it's loaded, the magazine in it must be missing at least one round, or the magazine ammo type can't match.
  if (weapon->contains
      && GET_MAGAZINE_AMMO_COUNT(weapon->contains) >= GET_MAGAZINE_BONDED_MAXAMMO(weapon->contains)
      && (ammotype == -1 || GET_MAGAZINE_AMMO_TYPE(weapon->contains) == ammotype))
    return FALSE;

  // Good to go.
  return TRUE;
}

ACMD(do_save) {
  send_to_char("Worry not! The game auto-saves all characters frequently, and also saves on quit and copyover, so there's no need to manually save.\r\n", ch);
}

ACMD(do_afk) {
  char cmd_buf[50] = { 'a', 'f', 'k', 0 };
  do_toggle(ch, cmd_buf, 0, 0);
}

ACMD(do_map) {
  send_to_char("Lost? ^WHAIL^ning a cab is a great way to get around, and you can always ask on the radio or in the newbie / OOC channels if you need directions. ASCII maps are available in HELP MAP.\r\n", ch);
}

ACMD(do_discord) {
#ifdef DISCORD_SERVER_URL
  send_to_char(ch, "Our Discord server can be found at %s. Looking forward to seeing you there!\r\n", DISCORD_SERVER_URL);
#else
  send_to_char(ch, "This game does not have a Discord server configured. Ask the staff to make one.\r\n");
#endif
}

ACMD(do_stop) {
  if (FIGHTING(ch)) {
    send_to_char("You can't stop in the middle of a fight-- you'll have to ^WFLEE^n instead!\r\n", ch);
    return;
  }

  // Stop with arguments.
  skip_spaces(&argument);
  one_argument(argument, buf);

  if (is_abbrev(buf, "following")) {
    if (ch->master) {
      stop_follower(ch);
    } else {
      send_to_char("You're not following anyone.\r\n", ch);
    }
    return;
  }

  if (AFF_FLAGGED(ch, AFF_PILOT) || PLR_FLAGGED(ch, PLR_REMOTE)) {
    struct veh_data *veh = NULL;
    RIG_VEH(ch, veh);

    if (SPEED_IDLE < veh->cspeed) {
      send_to_char("You bring the vehicle to a halt.\r\n", ch);
      send_to_veh("The vehicle slows to a stop.\r\n", veh, ch, FALSE);
      veh->cspeed = SPEED_IDLE;
    } else {
      send_to_char("Your vehicle isn't moving.\r\n", ch);
    }
    return;
  }

  if (IS_WORKING(ch)) {
    STOP_WORKING(ch);
    send_to_char("You stop working.\r\n", ch);
    return;
  }

  if (ch->in_veh && ch->in_veh->dest) {
    ch->in_veh->dest = 0;
    ch->in_veh->cspeed = SPEED_OFF;
    send_to_veh("The autonav disengages and you slow to a halt.\r\n", ch->in_veh, 0, TRUE);
    return;
  }

  send_to_char("You're not doing anything that the stop command recognizes. Feel free to use the ^WIDEA^n command to suggest another stoppable thing!\r\n", ch);
}

ACMD(do_closecombat) {
  if (IS_NPC(ch) || PLR_FLAGGED(ch, PLR_PAID_FOR_CLOSECOMBAT)) {
    if (AFF_FLAGGED(ch, AFF_CLOSECOMBAT)) {
      send_to_char("You decide you won't try to get inside your opponents' reach anymore.\r\n", ch);
      AFF_FLAGS(ch).RemoveBit(AFF_CLOSECOMBAT);
    } else {
      send_to_char("You decide to try to get inside your opponents' reach in fights.\r\n", ch);
      AFF_FLAGS(ch).SetBit(AFF_CLOSECOMBAT);
    }
  } else {
    send_to_char("You haven't trained in close combat yet. Find an adept trainer or other martial artist to begin.\r\n", ch);
  }
}

// Janky-ass way to do an in-game changelog leveraging existing systems.
ACMD(do_changelog) {
  rnum_t changelog_rnum = real_room(RM_CHANGELOG);

  if (changelog_rnum < 0) {
    mudlog_vfprintf(ch, LOG_SYSLOG, "SYSERR: Changelog room at %d does not exist!", RM_CHANGELOG);
    send_to_char(ch, "Sorry, the changelog command is currently offline. Staff have been notified.\r\n");
    return;
  }

  skip_spaces(&argument);

  int idx = atoi(argument);
  char command[1000];

  if (!*argument) {
    strlcpy(command, "list", sizeof(command));
  } else if (idx > 0) {
    snprintf(command, sizeof(command), "read %d", idx);
  } else {
    send_to_char("Please either use CHANGELOG on its own to see the list, or CHANGELOG <number> for details on a specific index.\r\n", ch);
    return;
  }

  // Store their current location.
  struct room_data *old_in_room = ch->in_room;
  struct veh_data *old_in_veh = ch->in_veh;

  // Move them to the changelog location.
  ch->in_room = &world[changelog_rnum];
  ch->in_veh = NULL;

  // Run their LIST or READ command again.
  command_interpreter(ch, command, GET_CHAR_NAME(ch));

  // Put them back where they came from.
  ch->in_room = old_in_room;
  ch->in_veh = old_in_veh;
}
