// Material-specific destruction FX + audio (agent FXTEST owns BRDestructionFx.cpp). Free functions; safe to call from
// the game thread only. May use / extend UBRFxSubsystem.
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRDestructionTypes.h"

class UWorld;

namespace BRDestFx
{
	/** Impact on a destructible surface (entry, and again at the exit face with bExit). DistM: shooter distance. */
	void Impact(UWorld* World, EBRDestMat Mat, const FBRDestHit& Hit, const FBRPenetration& Pen, bool bExit, float DistM);
	/** A piece broke off / an object shattered. SizeCm: bounding radius of what broke. MaterialId: BRData id if known
	 *  (else looked up near PosCm). */
	void Break(UWorld* World, EBRDestMat Mat, const FVector& PosCm, float SizeCm, FName MaterialId = NAME_None);
	/** A debris piece hit the ground / something (rate-limit inside). */
	void DebrisContact(UWorld* World, EBRDestMat Mat, const FVector& PosCm, float SpeedMs, float SizeCm, FName MaterialId = NAME_None);
}
