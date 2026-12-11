// corpse_physics.h
// Simple client-side physics for dead player bodies (gravity, world collision,
// slide with friction, small bounce). Enabled with cl_corpse_physics 1.
#ifndef CORPSE_PHYSICS_H
#define CORPSE_PHYSICS_H

struct tempent_s;

// set by MsgFunc_ClCorpse right before CreateCorpse(): entity index of the dead player
extern int g_iCorpsePlayerID;

void CorpsePhysics_Init();                          // register cvars (call once, from V_Init)
void CorpsePhysics_Track();                         // call once per frame, remembers player velocities
void CorpsePhysics_Attach( struct tempent_s *te );  // call at the end of CreateCorpse()

#endif
