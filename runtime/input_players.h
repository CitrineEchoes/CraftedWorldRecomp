#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
union SDL_Event;
#ifdef __cplusplus
extern "C" {
#endif
// SDL instance IDs are session-local. Requests are applied on the UI/event thread.
uint32_t input_primary_id(void);
uint32_t input_p2_id(void);
bool input_p2_assigned(void); // includes a disconnected controller awaiting reconnect
int input_p2_family(void);
void input_p2_assign(uint32_t id); // zero disconnects player two
void input_p2_service(uint32_t primary_id);
bool input_p2_event(const union SDL_Event *event);
bool input_p2_state(void *state, bool menu);
uint64_t input_p2_buttons_now(void);
void input_p2_rumble(float low, float high);
bool input_p2_test_device(uint32_t id); // only process-local test devices
// The keyboard and mouse as player 2 (input_p2_id() is this then): player 1 has its controller only
#define INPUT_P2_KBM 0xFFFFFFF0u
bool input_p2_kbm(void);
bool input_p2_takes_primary(void);            // player 2 has, or would get, player 1's only controller
uint32_t input_p2_choice(const char *choice, bool *found); // the device of a p2_device setting (found: it is here)
void input_p2_pad_choice(uint32_t id, char *out, size_t n); // a controller's p2_device setting
void input_primary_leave(uint32_t id);        // input.c: player 1 lets this controller go, for player 2
void input_primary_fill(void);                // input.c: player 1 without one takes the first there is
uint32_t input_p2_candidate(void);            // the controller to assign if the game asks for two players
int input_p2_candidate_family(void);          // its family, as input_p2_family
// The players' screen (ui/menu.mm menu_players_run): who joined, player 1's device first
void input_players_take(const uint32_t *ids, int n); // 2 to 4; done once input_players_taking is false
bool input_players_taking(void);
bool input_players_screen(void);              // that screen and its wait (the game's thread); false: cancelled
int input_extra_missing(void);                // whose controller is gone: bit 0 player 3, bit 1 player 4
bool input_players_joined(void);              // player 2 came by that screen
bool input_players_awaits(uint32_t id);       // a controller that player 2, 3 or 4 lost, back
bool input_kbm_taken(void);                   // the keyboard and mouse are not player 1's
// Players 3 and 4
bool input_extra_has(uint32_t id);            // that controller is player 3's or 4's
int input_extra_connected(void);              // how many of the two have one
int input_extra_wanted(void);                 // how many joined
int input_extra_begin(int most);              // a level is set up for that many more at most: how many come
bool input_extra_in_level(int player);        // (2: player 3, 3: player 4) the level has them, with or without a controller
bool input_extra_state(int player, void *state, bool menu);
bool input_extra_read(int player, void *state, bool menu);  // (also where the level hasn't them: the opening's choice)
uint32_t input_extra_id(int player);
void input_extra_rumble(int player, float low, float high);
#ifdef __cplusplus
}
#endif
