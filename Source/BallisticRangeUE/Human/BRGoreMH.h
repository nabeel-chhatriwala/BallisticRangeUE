// W9 MHGORE: the MetaHuman head for GORE (cranial destruction) and SLICE (katana cuts / decapitation). Owner: W9 MHGORE.
//
// A BR human may wear a MetaHuman face (UBRMHFaceComponent, W9 MHRIG): a separate skeletal mesh on the MetaHuman face
// skeleton that follows the body by bone name (FaceCS = FaceRef * Align * inv(BodyRef) * BodyCS) while the MakeHuman
// head section is hidden. Everything GORE / SLICE did to the old head has to happen to the face instead:
//   - cranial destruction: the skull / scalp / brain pieces are built from the POSED face (its own component-space pose,
//     incl. the facial joints RigLogic set), the face is hidden (SetHeadHidden) when they appear;
//   - a cut through the head / neck: the face is one more section of SLICE's cut (posed the same way); the side that stays
//     on the body is clipped by the face's clip material instances (mh_skin.json "clip": the BR face master as BlendMode
//     Masked with SLICE's SlicePlaneA/B/C), the severed side becomes SLICE's piece (face, eyes, teeth, the face's live
//     blood masks), its hair goes with the piece.
// When no MetaHuman face is active everything here returns null / false and GORE / SLICE run their old head path.
#pragma once
#include "CoreMinimal.h"

class AActor;
class ABRHumanTarget;
class USkeletalMeshComponent;
class UMaterialInterface;
class UBRMHFaceComponent;
namespace BRGore { struct FSkinSource; }

namespace BRGoreMH
{
	/** The visible MetaHuman face mesh of a human (MHRIG's component when active and not hidden, else a br.mhgore.TestFace
	 *  test face), null when the human wears its old head. */
	BALLISTICRANGEUE_API USkeletalMeshComponent* FaceMesh(const AActor* Human, UBRMHFaceComponent** OutComp = nullptr);
	/** True if C is that face. */
	BALLISTICRANGEUE_API bool IsFace(const AActor* Human, const USkeletalMeshComponent* C);
	/** Skin matrices of Src's bones from the FACE's current pose, expressed in the BODY's component space
	 *  (RefCS^-1 * FaceCS * FaceComp->BodyComp; rows, p' = p * M like BRGore::FPoseInput::Skin). */
	BALLISTICRANGEUE_API bool PoseMatrices(const BRGore::FSkinSource& Src, const USkeletalMeshComponent* Face, const USkeletalMeshComponent* Body, TArray<FMatrix44f>& Out);
	/** Material slot (index into Src->SlotNames) of the face skin the source's triangles use most (the head slot of the LOD it
	 *  was copied from: head_shader_shader at LOD0, head_LOD1_shader_shader at LOD1 ...), -1 if none. */
	BALLISTICRANGEUE_API int32 SkinSlot(const BRGore::FSkinSource& Src);
	/** CPU copy of one LOD of a skeletal mesh (like UBRGoreComponent::SkinSource, which is LOD0): MetaHuman LOD0 skin is
	 *  ~2x the old head's density, so the skull pieces come from a lower LOD (mh_skin.json tuning.gore.headPiecesLOD). */
	BALLISTICRANGEUE_API TSharedPtr<const BRGore::FSkinSource, ESPMode::ThreadSafe> SkinSourceLOD(const class USkeletalMesh* Mesh, int32 Lod);
	/** The highest LOD of Mesh that still has at least MinVerts vertices (0 if none): the face LOD whose density matches the
	 *  old head (the engine archetype's LOD0 is ~2x denser; MHGEN's Optimized faces start at MetaHuman LOD1 already). */
	BALLISTICRANGEUE_API int32 PickLOD(const class USkeletalMesh* Mesh, int32 MinVerts);
	/** mh_skin.json "tuning" object (MHGORE's tunables), never null. */
	BALLISTICRANGEUE_API TSharedPtr<class FJsonObject> Tuning();
	/** Is this face material slot skin (head / skin slots of every LOD)? */
	BALLISTICRANGEUE_API bool IsSkinSlotName(FName Slot);
	/** Hide / show the whole face (+ hair): MHRIG's SetHeadHidden, or the test face. */
	BALLISTICRANGEUE_API void SetHidden(const AActor* Human, bool bHidden);
	/** mh_skin.json "clip" instance of a face slot (the entry naming this face mesh, else "default"), null if none. */
	BALLISTICRANGEUE_API UMaterialInterface* ClipMaterial(const USkeletalMeshComponent* Face, FName Slot);
	/** Before SLICE clips the face: skin slots -> dynamic instances of the clip instances carrying the live parameters (blood
	 *  masks, skin state, animated maps); slots that are not skin (eyes, teeth, lashes...) are hidden when the head went with
	 *  the severed piece. Returns the number of skin slots switched. */
	BALLISTICRANGEUE_API int32 PrepareClip(USkeletalMeshComponent* Face, bool bHeadSevered, UObject* Outer);
	/** The face's hair / groom components follow a severed piece (attached, world transform kept). */
	BALLISTICRANGEUE_API int32 MoveHair(const AActor* Human, class USceneComponent* NewParent);
	/** A severed MetaHuman head keeps its hair: strand grooms are bound to the face mesh (they cannot ride a rigid piece), so
	 *  the groom components on the body are hidden and the hair CARDS meshes MHGEN lists in mh_faces.json ("hair"[].cards)
	 *  are attached to the piece, posed like the head was at the cut (HeadRel = the cards' world transform at the cut: the
	 *  face head bone's ref -> posed transform in the body frame, times the body frame at the cut). Returns the number of card
	 *  meshes attached. */
	BALLISTICRANGEUE_API int32 AttachHairCards(const AActor* Human, const USkeletalMeshComponent* Face, class USceneComponent* Piece, const FTransform& HeadRel,
	                                           const TArray<FName>* OnlySlots = nullptr);   // W11 FLOAT (ADD): only these hair slots (hair, eyebrows, eyelashes, beard, mustache, fuzz) leave with the piece; null = all
	/** W11 FLOAT: the hair slot of one of the face's hair components (its "MHGroom_<slot>" / "MHCards_<slot>" name), NAME_None if none. */
	BALLISTICRANGEUE_API FName HairSlotOf(const class UPrimitiveComponent* HairComp);
	/** Face head bone: reference -> current pose, expressed in the body component frame (for AttachHairCards). */
	BALLISTICRANGEUE_API bool HeadRel(const USkeletalMeshComponent* Face, const USkeletalMeshComponent* Body, FTransform& Out);
}
