/*
 * The achievements module's compact engine (devdocs/15-achievements-lean-engine.md): rcheevos
 * parses a set as before, then lean_compile() walks its triggers into a compact form (about a
 * tenth of rcheevos's memory) and lean_do_frame() evaluates that with a port of rcheevos's own
 * evaluation code. Built for the MCU and, in tools/rachk, for the PC, where it's checked against
 * rcheevos every frame on every set of the card.
 */

#ifndef LEAN_H
#define LEAN_H

#include <stdint.h>
#include <stddef.h>
#include "rc_runtime_types.h"
#include "rc_runtime.h"

typedef struct LEAN LEAN;

typedef void *(*lean_alloc_t)(void *ud, size_t n);          // the compact form's memory: NULL when there's none left
typedef void (*lean_event_t)(void *ud, uint32_t id, int event);
typedef int (*lean_io_t)(void *ud, void *buf, uint32_t n);   // read (lean_load) or write (lean_write) n bytes; 0, or <0 failed

#define LEAN_EV_TRIGGERED  1                                 // the achievement unlocked this frame

#define LEAN_OK            0
#define LEAN_E_NOMEM      -1                                 // alloc() returned NULL
#define LEAN_E_SCRATCH    -2                                 // the scratch area is too small for this set
#define LEAN_E_UNSUPPORTED -3                                // something rcheevos parsed that isn't compiled (a value memref)
#define LEAN_E_TOO_BIG    -4                                 // more than 65,535 of something
#define LEAN_E_IO         -5                                 // the read or write callback failed
#define LEAN_E_FORMAT     -6                                 // not a compact form this build knows

typedef struct {
	uint32_t triggers, groups, groups_unique, conditions, nodes_plain, nodes_expr, steps, consts;
	uint32_t counters, bits;                                 // the state's hit counters and bits
	uint32_t bytes;                                          // allocated through alloc(), in all
} LEAN_STATS;

// The compact form of every active trigger of rt (its memrefs shared as rcheevos shares them),
// allocated with alloc() in pieces of at most LEAN_CHUNK bytes; scratch is used during the
// compile only. The triggers start in rcheevos's WAITING state, as after rc_reset_trigger().
// LEAN_OK, or a LEAN_E_* with nothing kept. The compiler is built with LEAN_COMPILER (the PC);
// the MCU has the evaluator and lean_load() only.
#ifdef LEAN_COMPILER
int lean_compile(const rc_runtime_t *rt, lean_alloc_t alloc, void *alloc_ud, void *scratch, size_t scratch_size, LEAN **out);
#endif

// The compact form as bytes (the card's <game>.lean carries it; a header, the tables, the
// triggers' offsets) and back: lean_load() allocates the pieces in the same order and sizes as
// the compile did, so the layout in the heap is the same on both sides, and starts every trigger
// WAITING. The writes and reads come in order; the callback's return other than 0 ends it.
int lean_write(const LEAN *L, lean_io_t write, void *ud);
int lean_load(lean_io_t read, void *ud, lean_alloc_t alloc, void *alloc_ud, LEAN **out);
void lean_trigger_disable(LEAN *L, int i);                  // an unlocked achievement: never evaluated

// One frame: the reads updated from peek, then every trigger evaluated (last to first, as
// rc_runtime_do_frame()); ev() is called for each that unlocks.
void lean_do_frame(LEAN *L, rc_peek_t peek, void *peek_ud, lean_event_t ev, void *ev_ud);

int      lean_trigger_count(const LEAN *L);
uint32_t lean_trigger_id(const LEAN *L, int i);
int      lean_trigger_state(const LEAN *L, int i);          // RC_TRIGGER_STATE_*
uint32_t lean_trigger_measured(const LEAN *L, int i);
const LEAN_STATS *lean_stats(const LEAN *L);

// The plain reads, for the watch list: i in [0, count), the RA address and RC_MEMSIZE_* size.
int  lean_read_count(const LEAN *L);
void lean_read(const LEAN *L, int i, uint32_t *address, int *size);
// The expressions, likewise: the parent operand and modifier of expression i (see lean.c for
// the encoding); build_watch() will want the pointer chains from them (phase 2).

#define LEAN_CHUNK  32768                                    // a table's biggest piece (conditions, when a group needs it: 8, 16 or 32 KB; the rest 4 to 16 KB)

#endif
