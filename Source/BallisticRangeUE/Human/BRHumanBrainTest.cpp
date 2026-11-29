// W8 BEHAVIOR: console commands for the human brains (tests / debugging). See BRHumanBrainComponent.h.
//   br.human.BrainInfo                          every brain's state, affect, perception, body mode (BRBRAIN info lines)
//   br.human.BrainForce <all|near|index> <state> [holdS=10]   hold a state (calm alert afraid surrender pleading fleeing cowering hurt)
//   br.human.Detach <near|index> <bone>         BODYPHYS DetachSubtree (SLICE hook test): the subtree leaves the sim, bones stay attached
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRBodyPhysComponent.h"
#include "Human/BRHumanTarget.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "HAL/IConsoleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBrainTest, Log, All);

namespace BRHumanBrainTestLocal
{
	void Pick(UWorld* W, const FString& Which, TArray<UBRHumanBrainComponent*>& Out)
	{
		TArray<UBRHumanBrainComponent*> All;
		UBRHumanBrainComponent::AllBrains(W, All);
		All.Sort([](const UBRHumanBrainComponent& A, const UBRHumanBrainComponent& B) { return A.GetOwner()->GetName() < B.GetOwner()->GetName(); });
		Out.Reset();
		if (Which.IsEmpty() || Which.Equals(TEXT("all"), ESearchCase::IgnoreCase))
		{
			Out = All;
			return;
		}
		if (Which.Equals(TEXT("near"), ESearchCase::IgnoreCase))
		{
			const APawn* P = UGameplayStatics::GetPlayerPawn(W, 0);
			UBRHumanBrainComponent* Best = nullptr;
			double Bd = 1e18;
			for (UBRHumanBrainComponent* B : All)
			{
				const double D = P ? FVector::Dist(P->GetActorLocation(), B->GetOwner()->GetActorLocation()) : 0.0;
				if (D < Bd) { Bd = D; Best = B; }
			}
			if (Best) Out.Add(Best);
			return;
		}
		if (Which.IsNumeric())
		{
			const int32 I = FCString::Atoi(*Which);
			if (All.IsValidIndex(I)) Out.Add(All[I]);
			return;
		}
		for (UBRHumanBrainComponent* B : All)
		{
			if (B->GetOwner()->GetName().Contains(Which)) Out.Add(B);
		}
	}

	bool ParseState(const FString& S, EBRHumanState& Out)
	{
		for (int32 i = 0; i <= static_cast<int32>(EBRHumanState::Dead); ++i)
		{
			if (S.Equals(UBRHumanBrainComponent::StateName(static_cast<EBRHumanState>(i)), ESearchCase::IgnoreCase))
			{
				Out = static_cast<EBRHumanState>(i);
				return true;
			}
		}
		return false;
	}

	FAutoConsoleCommandWithWorldAndArgs GInfo(TEXT("br.human.BrainInfo"), TEXT("br.human.BrainInfo [all|near|index|name]: logs every brain (BRBRAIN info)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
		{
			TArray<UBRHumanBrainComponent*> L;
			Pick(W, A.Num() ? A[0] : FString(), L);
			for (UBRHumanBrainComponent* B : L)
			{
				UE_LOG(LogBRBrainTest, Log, TEXT("BRBRAIN info %s"), *B->Describe());
			}
			UE_LOG(LogBRBrainTest, Log, TEXT("BRBRAIN info: %d brains"), L.Num());
		}));

	FAutoConsoleCommandWithWorldAndArgs GForce(TEXT("br.human.BrainForce"), TEXT("br.human.BrainForce <all|near|index|name> <state> [holdS=10]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
		{
			EBRHumanState S = EBRHumanState::Calm;
			if (A.Num() < 2 || !ParseState(A[1], S))
			{
				UE_LOG(LogBRBrainTest, Warning, TEXT("usage: br.human.BrainForce <all|near|index|name> <calm|alert|afraid|surrender|pleading|fleeing|cowering|hurt> [holdS]"));
				return;
			}
			const float Hold = A.Num() > 2 ? FCString::Atof(*A[2]) : 10.f;
			TArray<UBRHumanBrainComponent*> L;
			Pick(W, A[0], L);
			for (UBRHumanBrainComponent* B : L)
			{
				B->ForceState(S, Hold);
				UE_LOG(LogBRBrainTest, Log, TEXT("BRBRAIN force %s -> %s for %.1f s"), *B->GetOwner()->GetName(), UBRHumanBrainComponent::StateName(S), Hold);
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GDetach(TEXT("br.human.Detach"), TEXT("br.human.Detach <near|index|name> <bone>: BODYPHYS DetachSubtree test"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
		{
			if (A.Num() < 2)
			{
				return;
			}
			TArray<UBRHumanBrainComponent*> L;
			Pick(W, A[0], L);
			for (UBRHumanBrainComponent* B : L)
			{
				if (UBRBodyPhysComponent* Bp = B->GetOwner()->FindComponentByClass<UBRBodyPhysComponent>())
				{
					const bool bOk = Bp->DetachSubtree(FName(*A[1]));
					UE_LOG(LogBRBrainTest, Log, TEXT("BRBRAIN detach %s %s: %d"), *B->GetOwner()->GetName(), *A[1], bOk ? 1 : 0);
				}
			}
		}));
}
