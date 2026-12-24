#ifndef DOCK_FRONT_H
#define DOCK_FRONT_H

#include "session.h"

/* Everything on the board that is slow and simple: power, the cradle's detection,
 * the button and the lights. A small task looks after them every few milliseconds,
 * and restarts the dock if the copying gets stuck. */

bool Front_Start(void);

DockButton Front_Button(void);           /* what happened since the last call */
void Front_Show(const DockView *view);
bool Front_PlayerHere(void);
void Front_PlayerPower(bool on);
void Front_PlayerFastCharge(bool on);
void Front_DrivePower(bool on);
bool Front_DrivePowered(void);           /* false also after a short circuit */
bool Front_WeakPower(void);

/* The copying says that it is getting on. */
void Front_Alive(void);

#endif /* DOCK_FRONT_H */
