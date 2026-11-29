/* Particle systems, part 9 (0x800C01AC .. 0x800C02CC): the four position evaluators of a particle system (the "draw kind"
 * of MBNewPsys, stored at MBPsys +0x6C and called by MBDrawPsys for every particle).  Four unlisted leaf routines.
 * Arguments: psys, out (float[3]), velocity (float[3], table entry), origin (float[3], table entry) and the age of the
 * particle as a float on the stack.  The position is origin + velocity * age; kind B scales the velocity by the system's
 * speed (+0x80), kinds C and D add the gravity (+0x90) as a second order term to the y component only. */
#include "gdl_fp.h"
#include "mb_psys.h"

#define PF_(a) GVAR(float, (a))

/* 0x800C01AC: out = origin + velocity * age. */
void MBPsysEvalLinear(gaddr psys, gaddr out, gaddr vel, gaddr org, float age)
{
    (void)psys;
    PF_(out) = PF_(org) + PF_(vel) * age;
    PF_(out + 4) = PF_(org + 4) + PF_(vel + 4) * age;
    PF_(out + 8) = PF_(org + 8) + PF_(vel + 8) * age;
}

/* 0x800C01E4: as above, y gets origin + (velocity + gravity * age) * age. */
void MBPsysEvalGravity(gaddr psys, gaddr out, gaddr vel, gaddr org, float age)
{
    float g = PF_(psys + 0x90);
    PF_(out) = PF_(org) + PF_(vel) * age;
    float y = PF_(vel + 4) + g * age;
    PF_(out + 4) = PF_(org + 4) + y * age;
    PF_(out + 8) = PF_(org + 8) + PF_(vel + 8) * age;
}

/* 0x800C0224: velocity scaled by the speed (+0x80) first. */
void MBPsysEvalSpeed(gaddr psys, gaddr out, gaddr vel, gaddr org, float age)
{
    float s = PF_(psys + 0x80);
    PF_(out) = PF_(org) + (s * PF_(vel)) * age;
    PF_(out + 4) = PF_(org + 4) + (PF_(psys + 0x80) * PF_(vel + 4)) * age;
    PF_(out + 8) = PF_(org + 8) + (PF_(psys + 0x80) * PF_(vel + 8)) * age;
}

/* 0x800C0274: speed and gravity. */
void MBPsysEvalSpeedGravity(gaddr psys, gaddr out, gaddr vel, gaddr org, float age)
{
    PF_(out) = PF_(org) + (PF_(psys + 0x80) * PF_(vel)) * age;
    float s = PF_(psys + 0x80) * PF_(vel + 4);
    float y = s + PF_(psys + 0x90) * age;
    PF_(out + 4) = PF_(org + 4) + y * age;
    PF_(out + 8) = PF_(org + 8) + (PF_(psys + 0x80) * PF_(vel + 8)) * age;
}
