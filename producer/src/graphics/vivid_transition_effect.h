/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VIVID_TRANSITION_EFFECT_H
#define VIVID_TRANSITION_EFFECT_H

/* Persisted effect IDs shared with the compositor shader. Resolve random
 * once per switch so every output on a cloned route sees the same effect. */
#define VIVID_TRANSITION_NONE 0
#define VIVID_TRANSITION_FADE 1
#define VIVID_TRANSITION_SLIDE_LEFT 2
#define VIVID_TRANSITION_SLIDE_RIGHT 3
#define VIVID_TRANSITION_SLIDE_UP 4
#define VIVID_TRANSITION_SLIDE_DOWN 5
#define VIVID_TRANSITION_CIRCLE_OUT 6
#define VIVID_TRANSITION_CIRCLE_IN 7
#define VIVID_TRANSITION_DIAGONAL 8
#define VIVID_TRANSITION_RANDOM 9

#endif
