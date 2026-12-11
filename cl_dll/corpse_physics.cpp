// corpse_physics.cpp
//
// Client-side "dead body" physics for cs16-client.
//
// What it does (when cl_corpse_physics is 1):
//   - the body keeps the velocity its player had just before dying (so a running
//     player slides forward a bit instead of freezing on the spot)
//   - gravity, so bodies that spawn in the air fall down
//   - collision with the world (floors, walls, slopes), small bounce on hard landings
//   - ground friction, then the body goes to sleep and costs nothing
//
// It is NOT a bone ragdoll: the body plays its normal death animation and moves as
// one rigid piece.
//
// cvars:
//   cl_corpse_physics   1    0 = off (stock behaviour)
//   cl_corpse_impulse   0.7  how much of the player's velocity the body inherits
//   cl_corpse_friction  4    ground friction while sliding (higher = stops sooner)

#include "hud.h"
#include "cl_util.h"
#include "const.h"
#include "entity_state.h"
#include "cl_entity.h"
#include "pm_defs.h"
#include "pmtrace.h"
#include "event_api.h"
#include "r_efx.h"
#include "corpse_physics.h"

#include <math.h>
#include <string.h>

#ifndef PM_WORLD_ONLY
#define PM_WORLD_ONLY 8
#endif

// defined in ev_cs16.cpp
void RemoveBody( TEMPENTITY *te, float frametime, float current_time );

int g_iCorpsePlayerID = 0;

static cvar_t *cl_corpse_physics;
static cvar_t *cl_corpse_impulse;
static cvar_t *cl_corpse_friction;

#define MAX_CORPSE_BODIES 64

struct corpse_body_t
{
	TEMPENTITY *te;
	Vector vel;
	float rest;
	bool asleep;
};

struct player_track_t
{
	Vector vel;
	float time;
};

static corpse_body_t g_bodies[MAX_CORPSE_BODIES];
static player_track_t g_tracks[33];

static void CorpsePhysicsThink( TEMPENTITY *te, float frametime, float current_time );

void CorpsePhysics_Init()
{
	cl_corpse_physics  = gEngfuncs.pfnRegisterVariable( "cl_corpse_physics", "1", FCVAR_ARCHIVE );
	cl_corpse_impulse  = gEngfuncs.pfnRegisterVariable( "cl_corpse_impulse", "0.7", FCVAR_ARCHIVE );
	cl_corpse_friction = gEngfuncs.pfnRegisterVariable( "cl_corpse_friction", "4", FCVAR_ARCHIVE );
}

// Remember the last "fast" velocity of every player. The corpse message can arrive
// after the player has already stopped, so the velocity at that moment alone is not enough.
void CorpsePhysics_Track()
{
	if ( !cl_corpse_physics || cl_corpse_physics->value <= 0.0f )
		return;

	float now = gEngfuncs.GetClientTime();

	for ( int i = 1; i <= 32; i++ )
	{
		cl_entity_t *ent = gEngfuncs.GetEntityByIndex( i );
		if ( !ent || !ent->player )
			continue;

		float vx = ent->curstate.velocity[0];
		float vy = ent->curstate.velocity[1];
		float vz = ent->curstate.velocity[2];

		if ( sqrtf( vx * vx + vy * vy ) > 40.0f )
		{
			g_tracks[i].vel = Vector( vx, vy, vz );
			g_tracks[i].time = now;
		}
	}
}

static void CorpseStep( TEMPENTITY *te, corpse_body_t &b, float dt )
{
	float gravity = gEngfuncs.pfnGetCvarFloat( "sv_gravity" );
	if ( gravity <= 0.0f )
		gravity = 800.0f;

	Vector org( te->entity.origin[0], te->entity.origin[1], te->entity.origin[2] );
	Vector vel = b.vel;
	bool onGround = false;
	float timeLeft = dt;

	vel.z -= gravity * dt;

	gEngfuncs.pEventAPI->EV_PushPMStates();
	gEngfuncs.pEventAPI->EV_SetTraceHull( 0 );

	for ( int bump = 0; bump < 4 && timeLeft > 0.0f; bump++ )
	{
		Vector end = org + vel * timeLeft;
		pmtrace_t tr;

		gEngfuncs.pEventAPI->EV_PlayerTrace( org, end, PM_WORLD_ONLY, -1, &tr );

		if ( tr.allsolid || tr.startsolid )
		{
			// spawned inside geometry (for example a crouched player): leave it where it is
			vel = Vector( 0.0f, 0.0f, 0.0f );
			b.asleep = true;
			break;
		}

		if ( tr.fraction > 0.0f )
			org = Vector( tr.endpos[0], tr.endpos[1], tr.endpos[2] );

		if ( tr.fraction >= 1.0f )
			break;

		timeLeft *= ( 1.0f - tr.fraction );

		Vector n( tr.plane.normal[0], tr.plane.normal[1], tr.plane.normal[2] );
		float into = vel.x * n.x + vel.y * n.y + vel.z * n.z;
		float bounce = 0.0f;

		if ( n.z > 0.7f )
		{
			onGround = true;
			if ( into < -150.0f )
				bounce = 0.2f;	// small bounce on hard landings
		}

		vel = vel - n * ( into * ( 1.0f + bounce ) );
	}

	gEngfuncs.pEventAPI->EV_PopPMStates();

	if ( onGround )
	{
		float f = 1.0f - cl_corpse_friction->value * dt;
		if ( f < 0.0f )
			f = 0.0f;
		vel.x *= f;
		vel.y *= f;
	}

	te->entity.origin[0] = org.x;
	te->entity.origin[1] = org.y;
	te->entity.origin[2] = org.z;
	b.vel = vel;

	// resting on the ground and (almost) not moving: go to sleep
	if ( onGround && vel.x * vel.x + vel.y * vel.y < 16.0f && vel.z > -20.0f )
	{
		b.rest += dt;
		if ( b.rest > 0.3f )
		{
			b.vel = Vector( 0.0f, 0.0f, 0.0f );
			b.asleep = true;
		}
	}
	else
	{
		b.rest = 0.0f;
	}
}

static void CorpsePhysicsThink( TEMPENTITY *te, float frametime, float current_time )
{
	if ( cl_corpse_physics && cl_corpse_physics->value > 0.0f && frametime > 0.0f )
	{
		for ( int i = 0; i < MAX_CORPSE_BODIES; i++ )
		{
			if ( g_bodies[i].te == te )
			{
				if ( !g_bodies[i].asleep )
					CorpseStep( te, g_bodies[i], frametime > 0.1f ? 0.1f : frametime );
				break;
			}
		}
	}

	// keep the stock behaviour (sinking after cl_corpsestay)
	RemoveBody( te, frametime, current_time );
}

void CorpsePhysics_Attach( TEMPENTITY *te )
{
	int id = g_iCorpsePlayerID;
	g_iCorpsePlayerID = 0;

	if ( !te || !cl_corpse_physics || cl_corpse_physics->value <= 0.0f )
		return;

	float now = gEngfuncs.GetClientTime();
	int slot = -1, freeSlot = -1;

	for ( int i = 0; i < MAX_CORPSE_BODIES; i++ )
	{
		corpse_body_t &b = g_bodies[i];

		// forget bodies that are gone (the temp entity slot was freed or reused)
		if ( b.te && ( b.te->callback != CorpsePhysicsThink || b.te->die <= now ) )
			b.te = NULL;

		if ( b.te == te )
			slot = i;
		else if ( !b.te && freeSlot < 0 )
			freeSlot = i;
	}

	if ( slot < 0 )
		slot = ( freeSlot >= 0 ) ? freeSlot : 0;

	// initial velocity: what the player had when he died
	Vector vel( 0.0f, 0.0f, 0.0f );

	if ( id >= 1 && id <= 32 )
	{
		cl_entity_t *ent = gEngfuncs.GetEntityByIndex( id );
		if ( ent )
			vel = Vector( ent->curstate.velocity[0], ent->curstate.velocity[1], ent->curstate.velocity[2] );

		float age = now - g_tracks[id].time;
		if ( g_tracks[id].time > 0.0f && age >= 0.0f && age < 1.0f )
		{
			Vector tv = g_tracks[id].vel * expf( -age * 1.5f );
			if ( tv.Length() > vel.Length() )
				vel = tv;
		}
	}

	vel = vel * cl_corpse_impulse->value;

	float len = vel.Length();
	if ( len > 500.0f )
		vel = vel * ( 500.0f / len );

	g_bodies[slot].te = te;
	g_bodies[slot].vel = vel;
	g_bodies[slot].rest = 0.0f;
	g_bodies[slot].asleep = false;

	// we move the body ourselves, so the engine must not trace/move it as well
	te->callback = CorpsePhysicsThink;
	te->hitcallback = NULL;
	te->flags &= ~( FTENT_COLLIDEWORLD | FTENT_BODYTRACE );
	te->bounceFactor = 0.0f;
}
