#include "NiagaraDslToolset.h"

#include "NiagaraDslComments.h"
#include "NiagaraDslCompat.h"
#include "NiagaraDslDiskSync.h"
#include "NiagaraDslDomain.h"
#include "NiagaraDslErrorCodes.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslScratchPad.h"
#include "NiagaraDslSupportAssets.h"
#include "GraphDsl/DslFormatter.h"
#include "GraphDsl/DslParser.h"
#include "GraphDsl/DslTextEdits.h"
#include "GraphDsl/GraphDslDocs.h"
#include "GraphDsl/GraphDslLowerKit.h"
#include "GraphDsl/GraphDslService.h"
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
#include "NiagaraDataChannelAsset.h"
#endif
#include "NiagaraEffectType.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraParameterCollection.h"
#include "NiagaraScript.h"
#include "NiagaraSystem.h"
#include "ScopedTransaction.h"

namespace
{
	TArray<UE::GraphDsl::FDslTextEdit> ToCoreEdits(const TArray<FGraphDslTextReplacement>& BoundaryEdits)
	{
		TArray<UE::GraphDsl::FDslTextEdit> Out;
		Out.Reserve(BoundaryEdits.Num());
		for (const FGraphDslTextReplacement& Edit : BoundaryEdits)
		{
			UE::GraphDsl::FDslTextEdit CoreEdit;
			CoreEdit.OldString = Edit.OldString;
			CoreEdit.NewString = Edit.NewString;
			CoreEdit.bReplaceAll = Edit.bReplaceAll;
			Out.Add(MoveTemp(CoreEdit));
		}
		return Out;
	}

	FGraphDslWriteResult ToWriteResult(UE::GraphDsl::FGraphDslResult&& CoreResult)
	{
		FGraphDslWriteResult Out;
		Out.bDslOmitted = CoreResult.bDslMatchesInput;
		if (!Out.bDslOmitted)
		{
			Out.Dsl = MoveTemp(CoreResult.Dsl);
		}
		Out.Revision = MoveTemp(CoreResult.Revision);
		Out.Warnings = MoveTemp(CoreResult.Warnings);
		return Out;
	}

	UE::GraphDsl::NiagaraDsl::FNiagaraDslDomain& NiagaraDomain()
	{
		return UE::GraphDsl::NiagaraDsl::FNiagaraDslDomain::Get();
	}

	bool IsSubDocumentScope(const FString& Scope)
	{
		if (Scope.IsEmpty())
		{
			return false;
		}
		TArray<FString> Segments;
		if (!UE::GraphDsl::NiagaraDsl::Bridge::SplitScopeSegments(Scope, Segments))
		{
			return false;
		}
		if (Segments.Num() >= 2 && Segments[0].Equals(TEXT("system"), ESearchCase::IgnoreCase))
		{
			return true;
		}
		if (Segments.Num() >= 3 && Segments[0].Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
		{
			return true;
		}
		if (Segments.Num() >= 1 && (Segments[0].Equals(TEXT("settings"), ESearchCase::IgnoreCase)
			|| Segments[0].Equals(TEXT("stage"), ESearchCase::IgnoreCase)
			|| Segments[0].Equals(TEXT("sim-stage"), ESearchCase::IgnoreCase)
			|| Segments[0].Equals(TEXT("event-handler"), ESearchCase::IgnoreCase)
			|| Segments[0].Equals(TEXT("renderer"), ESearchCase::IgnoreCase)))
		{
			return true;
		}
		return false;
	}

	FString FormatOutlineDocument(const TArray<UE::GraphDsl::FDslForm>& Forms)
	{
		using namespace UE::GraphDsl;
#if NIAGARA_DSL_USE_NATIVE_GRAPHDSL
		TSet<FDslName> BlockHeads;
		for (const FString& Head : NiagaraDomain().GetInfo().DisplayBlockHeads)
		{
			BlockHeads.Add(FDslName(Head));
		}
		return FDslFormatter::Format(Forms, BlockHeads.IsEmpty() ? nullptr : &BlockHeads);
#else
		FDslFormatOptions Opts;
		Opts.DisplayBlockHeads = NiagaraDomain().GetInfo().DisplayBlockHeads;
		return FormatDslDocument(Forms, Opts);
#endif
	}

	void TruncateOutlineFormsRecursive(
		TArray<UE::GraphDsl::FDslForm>& Forms,
		int32 MaxStringChars,
		int32& OutTruncatedCount,
		bool bInsideHlslOrCode = false)
	{
		using namespace UE::GraphDsl;
		const bool bSkeletonMode = (MaxStringChars <= 0);
		const int32 EffectiveLimit = bSkeletonMode ? 64 : FMath::Max(16, MaxStringChars);

		for (FDslForm& Form : Forms)
		{
			if (Form.Kind == EDslFormKind::String)
			{
				const int32 OrigLen = Form.StringValue.Len();
				if (bSkeletonMode && bInsideHlslOrCode && OrigLen > 0)
				{
					Form.StringValue = FString::Printf(TEXT("<%d chars omitted; use narrower Scope or Read()>"), OrigLen);
					++OutTruncatedCount;
				}
				else if (OrigLen > EffectiveLimit)
				{
					FString Preview = Form.StringValue.Left(EffectiveLimit);
					Preview.ReplaceInline(TEXT("\r\n"), TEXT(" "));
					Preview.ReplaceInline(TEXT("\n"), TEXT(" "));
					Preview.ReplaceInline(TEXT("\t"), TEXT(" "));
					Form.StringValue = FString::Printf(TEXT("%s... <%d chars total; use narrower Scope or Read()>"), *Preview, OrigLen);
					++OutTruncatedCount;
				}
				continue;
			}

			if (Form.Kind != EDslFormKind::List || Form.Items.IsEmpty())
			{
				continue;
			}

			const FString Head = Form.Head();
			if (bSkeletonMode && (Head.Equals(TEXT("curve"), ESearchCase::CaseSensitive) || Head.Equals(TEXT("color-curve"), ESearchCase::CaseSensitive)))
			{
				// Keep header keywords plus first/last key tuples when a curve has > 4 key tuples.
				int32 FirstTupleIdx = 1;
				while (FirstTupleIdx < Form.Items.Num() && Form.Items[FirstTupleIdx].IsKeyword())
				{
					FirstTupleIdx += 2;
				}
				const int32 NumKeys = Form.Items.Num() - FirstTupleIdx;
				if (NumKeys > 4)
				{
					TArray<FDslForm> Compact;
					for (int32 i = 0; i < FirstTupleIdx; ++i)
					{
						Compact.Add(MoveTemp(Form.Items[i]));
					}
					Compact.Add(MoveTemp(Form.Items[FirstTupleIdx]));
					Compact.Add(FDslForm::MakeString(FString::Printf(TEXT("... %d keys omitted ..."), NumKeys - 2)));
					Compact.Add(MoveTemp(Form.Items.Last()));
					Form.Items = MoveTemp(Compact);
					++OutTruncatedCount;
					continue;
				}
			}

			const bool bIsHlslForm = Head.Equals(TEXT("hlsl"), ESearchCase::CaseSensitive);
			for (int32 i = 0; i < Form.Items.Num(); ++i)
			{
				bool bChildIsCode = bIsHlslForm && (i == 1);
				if (!bChildIsCode && i > 0 && Form.Items[i - 1].IsKeyword()
					&& Form.Items[i - 1].KeywordBody().Equals(TEXT("code"), ESearchCase::CaseSensitive))
				{
					bChildIsCode = true;
				}
				TArray<FDslForm> Single;
				Single.Add(MoveTemp(Form.Items[i]));
				TruncateOutlineFormsRecursive(Single, MaxStringChars, OutTruncatedCount, bChildIsCode);
				Form.Items[i] = MoveTemp(Single[0]);
			}
		}
	}

	void MaybeAutoSaveAfterWrite(const FString& AssetPath, bool bSave, FGraphDslWriteResult& InOutResult)
	{
		if (!bSave || InOutResult.Revision.IsEmpty())
		{
			return;
		}
		FString SavedAsset, ExportedDsl, SaveErr;
		if (!UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().SaveAssetSilently(
			AssetPath,
			/*bExportDsl=*/true,
			/*bRespectAutoExportSettings=*/true,
			SavedAsset,
			ExportedDsl,
			SaveErr))
		{
			InOutResult.Warnings.Add(FString::Printf(TEXT("[save-failed] Asset updated in memory, but bSave failed: %s"), *SaveErr));
		}
	}

	// Works around UE 5.9 GraphDslDiffPlanner.cpp:444 dropping top-level container `;` comment-only edits
	// when an active session exists on Write or Edit. Applies changed top-level comments directly inside
	// a transaction and returns true if any top-level comment was updated.
	bool SyncDroppedTopLevelComments(const FString& AssetPath, const FString& TargetDsl, const FString& RaisedDsl)
	{
		using namespace UE::GraphDsl;
		using namespace UE::GraphDsl::NiagaraDsl;

		TValueOrError<TArray<FDslForm>, FDslParseError> WantRes = FDslParser::Parse(TargetDsl);
		TValueOrError<TArray<FDslForm>, FDslParseError> HaveRes = FDslParser::Parse(RaisedDsl);
		if (WantRes.HasError() || HaveRes.HasError())
		{
			return false;
		}

		TMap<FString, FString> HaveComments;
		for (const FDslForm& F : HaveRes.GetValue())
		{
			if (IsListForm(F) && F.Items.Num() >= 2 && IsSymbolForm(F.Items[1]))
			{
				const FString Key = F.Head().ToLower() + TEXT(":") + F.Items[1].StringValue;
				HaveComments.Add(Key, Comments::ExtractFormComment(F));
			}
		}

		struct FTopCommentDelta
		{
			FString Head;
			FString Name;
			FString Comment;
		};
		TArray<FTopCommentDelta> Deltas;
		for (const FDslForm& F : WantRes.GetValue())
		{
			if (!IsListForm(F) || F.Items.Num() < 2 || !IsSymbolForm(F.Items[1]))
			{
				continue;
			}
			const FString Head = F.Head();
			const FString Name = F.Items[1].StringValue;
			const FString Key = Head.ToLower() + TEXT(":") + Name;
			const FString WantComment = Comments::ExtractFormComment(F);
			const FString* HavePtr = HaveComments.Find(Key);
			if (HavePtr && *HavePtr != WantComment)
			{
				Deltas.Add({ Head, Name, WantComment });
			}
		}
		if (Deltas.IsEmpty())
		{
			return false;
		}

		UObject* Asset = LoadObject<UObject>(nullptr, *AssetPath);
		if (!Asset)
		{
			return false;
		}

		FScopedTransaction Tx(FText::FromString(TEXT("NiagaraDsl: Update Top-Level Comments")));
		bool bChanged = false;
		if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
		{
			for (const FTopCommentDelta& D : Deltas)
			{
				if (D.Head.Equals(TEXT("system"), ESearchCase::IgnoreCase))
				{
					Comments::WriteStackComment(Comments::GetSystemStackEditorData(*System), Comments::KeySystem(), D.Comment);
					bChanged = true;
				}
				else if (D.Head.Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
				{
					if (UNiagaraScript* SP = ScratchPad::FindScratchPadScript(*System, D.Name))
					{
						Comments::WriteScriptComment(SP, D.Comment);
						bChanged = true;
					}
				}
				else if (D.Head.Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
				{
					for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
					{
						if (Handle.GetName() == FName(*D.Name))
						{
							if (Bridge::IsStatelessEmitter(Handle))
							{
								Comments::WriteStackComment(Comments::GetSystemStackEditorData(*System), Comments::KeyStatelessEmitter(Handle.GetId()), D.Comment);
								bChanged = true;
							}
							else if (const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
							{
								Comments::WriteStackComment(Comments::GetEmitterStackEditorData(*Data), Comments::KeyEmitter(), D.Comment);
								bChanged = true;
							}
							break;
						}
					}
				}
			}
		}
		else if (UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Asset))
		{
			if (const FVersionedNiagaraEmitterData* Data = Emitter->GetLatestEmitterData())
			{
				Comments::WriteStackComment(Comments::GetEmitterStackEditorData(*Data), Comments::KeyEmitter(), Deltas[0].Comment);
				bChanged = true;
			}
		}
		else if (UNiagaraScript* Script = Cast<UNiagaraScript>(Asset))
		{
			Comments::WriteScriptComment(Script, Deltas[0].Comment);
			bChanged = true;
		}
		else if (Cast<UNiagaraEffectType>(Asset)
			|| Cast<UNiagaraParameterCollection>(Asset)
			|| Cast<UNiagaraParameterCollectionInstance>(Asset)
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
			|| Cast<UNiagaraDataChannelAsset>(Asset)
#endif
			)
		{
			Comments::WriteObjectMetaComment(Asset, Deltas[0].Comment);
			bChanged = true;
		}
		return bChanged;
	}

	// Clean LCS unified line diff matching BlueprintDslToolset::Diff's simplicity.
	FString ComputeUnifiedLineDiff(const FString& OldText, const FString& NewText)
	{
		if (OldText.Equals(NewText, ESearchCase::CaseSensitive))
		{
			return FString();
		}

		const TArray<FString> OldLines = UE::GraphDsl::SplitLines(OldText);
		const TArray<FString> NewLines = UE::GraphDsl::SplitLines(NewText);
		const int32 M = OldLines.Num();
		const int32 N = NewLines.Num();

		// Classic DP LCS table (canonical Niagara DSL files are compact: typically 30~400 lines).
		TArray<int32> DP;
		DP.SetNumZeroed((M + 1) * (N + 1));
		auto At = [N](int32 I, int32 J) -> int32 { return I * (N + 1) + J; };

		for (int32 I = M - 1; I >= 0; --I)
		{
			for (int32 J = N - 1; J >= 0; --J)
			{
				if (OldLines[I].Equals(NewLines[J], ESearchCase::CaseSensitive))
				{
					DP[At(I, J)] = DP[At(I + 1, J + 1)] + 1;
				}
				else
				{
					DP[At(I, J)] = FMath::Max(DP[At(I + 1, J)], DP[At(I, J + 1)]);
				}
			}
		}

		TArray<FString> DiffLines;
		int32 I = 0;
		int32 J = 0;
		while (I < M || J < N)
		{
			if (I < M && J < N && OldLines[I].Equals(NewLines[J], ESearchCase::CaseSensitive))
			{
				DiffLines.Add(TEXT("  ") + OldLines[I]);
				++I;
				++J;
			}
			else if (J < N && (I == M || DP[At(I, J + 1)] >= DP[At(I + 1, J)]))
			{
				DiffLines.Add(TEXT("+ ") + NewLines[J]);
				++J;
			}
			else
			{
				DiffLines.Add(TEXT("- ") + OldLines[I]);
				++I;
			}
		}

		return FString::Join(DiffLines, TEXT("\n"));
	}
}

FString UNiagaraDslToolset::CreateSystem(const FString& AssetName, const FString& FolderPath)
{
	FString ErrorMsg;
	UNiagaraSystem* NewSystem = UE::GraphDsl::NiagaraDsl::Bridge::CreateEmptyNiagaraSystemAsset(AssetName, FolderPath, ErrorMsg);
	if (!NewSystem)
	{
		const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
			UE::GraphDsl::NiagaraDsl::ErrorCodes::CreateFailed,
			UE::GraphDsl::EGraphDslErrorKind::Internal,
			ErrorMsg);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
		return FString();
	}
	return NewSystem->GetPathName();
}

FString UNiagaraDslToolset::CreateEmitter(const FString& AssetName, const FString& FolderPath, const FString& ParentEmitterPath)
{
	FString ErrorMsg;
	UNiagaraEmitter* NewEmitter = UE::GraphDsl::NiagaraDsl::Bridge::CreateStandaloneEmitterAsset(AssetName, FolderPath, ParentEmitterPath, ErrorMsg);
	if (!NewEmitter)
	{
		const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
			UE::GraphDsl::NiagaraDsl::ErrorCodes::CreateFailed,
			UE::GraphDsl::EGraphDslErrorKind::BadArgs,
			ErrorMsg);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
		return FString();
	}
	return NewEmitter->GetPathName();
}

FString UNiagaraDslToolset::CreateScript(const FString& AssetName, const FString& FolderPath, const FString& Usage)
{
	ENiagaraScriptUsage ParsedUsage = ENiagaraScriptUsage::Module;
	if (Usage.IsEmpty() || Usage.Equals(TEXT("Module"), ESearchCase::IgnoreCase))
	{
		ParsedUsage = ENiagaraScriptUsage::Module;
	}
	else if (Usage.Equals(TEXT("DynamicInput"), ESearchCase::IgnoreCase))
	{
		ParsedUsage = ENiagaraScriptUsage::DynamicInput;
	}
	else if (Usage.Equals(TEXT("Function"), ESearchCase::IgnoreCase))
	{
		ParsedUsage = ENiagaraScriptUsage::Function;
	}
	else
	{
		const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
			UE::GraphDsl::NiagaraDsl::ErrorCodes::InvalidValue,
			UE::GraphDsl::EGraphDslErrorKind::BadArgs,
			FString::Printf(TEXT("Invalid script Usage '%s'. Expected \"Module\", \"DynamicInput\", or \"Function\"."), *Usage));
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
		return FString();
	}

	FString ErrorMsg;
	UNiagaraScript* NewScript = UE::GraphDsl::NiagaraDsl::Bridge::CreateStandaloneScriptAsset(AssetName, FolderPath, ParsedUsage, ErrorMsg);
	if (!NewScript)
	{
		const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
			UE::GraphDsl::NiagaraDsl::ErrorCodes::CreateFailed,
			UE::GraphDsl::EGraphDslErrorKind::Internal,
			ErrorMsg);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
		return FString();
	}
	return NewScript->GetPathName();
}

FString UNiagaraDslToolset::CreateEffectType(const FString& AssetName, const FString& FolderPath)
{
	FString ErrorMsg;
	UNiagaraEffectType* NewAsset = UE::GraphDsl::NiagaraDsl::SupportAssets::CreateEffectTypeAsset(AssetName, FolderPath, ErrorMsg);
	if (!NewAsset)
	{
		const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
			UE::GraphDsl::NiagaraDsl::ErrorCodes::CreateFailed,
			UE::GraphDsl::EGraphDslErrorKind::Internal,
			ErrorMsg);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
		return FString();
	}
	return NewAsset->GetPathName();
}

FString UNiagaraDslToolset::CreateParameterCollection(const FString& AssetName, const FString& FolderPath, const FString& Namespace)
{
	FString ErrorMsg;
	UNiagaraParameterCollection* NewAsset = UE::GraphDsl::NiagaraDsl::SupportAssets::CreateParameterCollectionAsset(AssetName, FolderPath, Namespace, ErrorMsg);
	if (!NewAsset)
	{
		const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
			UE::GraphDsl::NiagaraDsl::ErrorCodes::CreateFailed,
			UE::GraphDsl::EGraphDslErrorKind::Internal,
			ErrorMsg);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
		return FString();
	}
	return NewAsset->GetPathName();
}

FString UNiagaraDslToolset::CreateParameterCollectionInstance(const FString& AssetName, const FString& FolderPath, const FString& CollectionPath)
{
	FString ErrorMsg;
	UNiagaraParameterCollectionInstance* NewAsset = UE::GraphDsl::NiagaraDsl::SupportAssets::CreateParameterCollectionInstanceAsset(
		AssetName, FolderPath, CollectionPath, ErrorMsg);
	if (!NewAsset)
	{
		const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
			UE::GraphDsl::NiagaraDsl::ErrorCodes::CreateFailed,
			UE::GraphDsl::EGraphDslErrorKind::BadArgs,
			ErrorMsg);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
		return FString();
	}
	return NewAsset->GetPathName();
}

FString UNiagaraDslToolset::CreateDataChannel(const FString& AssetName, const FString& FolderPath, const FString& ChannelClass)
{
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
	FString ErrorMsg;
	UNiagaraDataChannelAsset* NewAsset = UE::GraphDsl::NiagaraDsl::SupportAssets::CreateDataChannelAsset(
		AssetName, FolderPath, ChannelClass, ErrorMsg);
	if (!NewAsset)
	{
		const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
			UE::GraphDsl::NiagaraDsl::ErrorCodes::CreateFailed,
			UE::GraphDsl::EGraphDslErrorKind::BadArgs,
			ErrorMsg);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
		return FString();
	}
	return NewAsset->GetPathName();
#else
	const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
		UE::GraphDsl::NiagaraDsl::ErrorCodes::CreateFailed,
		UE::GraphDsl::EGraphDslErrorKind::BadArgs,
		TEXT("UNiagaraDataChannelAsset (CreateDataChannel) requires Unreal Engine 5.4+."));
	UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
	return FString();
#endif
}

FGraphDslReadResult UNiagaraDslToolset::Read(const FString& AssetPath, const FString& Scope)
{
	using namespace UE::GraphDsl;

	TValueOrError<FGraphDslResult, FGraphDslError> Result =
		FGraphDslService::Get().Read(NiagaraDomain(), AssetPath, Scope, /*bIncludePositions=*/false);
	if (Result.HasError())
	{
		const FString ErrStr = Result.GetError().FormatForModel();
		UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDslToolset::Read failed: %s"), *ErrStr);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(ErrStr);
		return FGraphDslReadResult();
	}

	FGraphDslResult CoreResult = Result.StealValue();
	FGraphDslReadResult Out;
	Out.Dsl = MoveTemp(CoreResult.Dsl);
	Out.Revision = MoveTemp(CoreResult.Revision);
	return Out;
}

FGraphDslReadResult UNiagaraDslToolset::ReadOutline(const FString& AssetPath, const FString& Scope, int32 MaxStringChars)
{
	using namespace UE::GraphDsl;

	// Run real Read() first so GraphDslService records the full untruncated BaselineText session
	// and computes the exact canonical Revision token usable directly by Edit().
	TValueOrError<FGraphDslResult, FGraphDslError> Result =
		FGraphDslService::Get().Read(NiagaraDomain(), AssetPath, Scope, /*bIncludePositions=*/false);
	if (Result.HasError())
	{
		const FString ErrStr = Result.GetError().FormatForModel();
		UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDslToolset::ReadOutline failed: %s"), *ErrStr);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(ErrStr);
		return FGraphDslReadResult();
	}

	FGraphDslResult CoreResult = Result.StealValue();
	const int32 FullChars = CoreResult.Dsl.Len();

	FGraphDslReadResult Out;
	Out.Revision = MoveTemp(CoreResult.Revision);

	TValueOrError<TArray<FDslForm>, FDslParseError> Parsed = FDslParser::Parse(CoreResult.Dsl);
	if (Parsed.HasError())
	{
		Out.Dsl = MoveTemp(CoreResult.Dsl);
		return Out;
	}

	TArray<FDslForm> OutlineForms = Parsed.StealValue();
	int32 TruncatedCount = 0;
	TruncateOutlineFormsRecursive(OutlineForms, MaxStringChars, TruncatedCount);

	const FString Body = FormatOutlineDocument(OutlineForms);
	const FString Header = FString::Printf(
		TEXT("; [OUTLINE] %d item(s) truncated (full=%d chars, outline=%d chars, maxStringChars=%d).\n"
		     "; Revision matches full canonical Scope: call Edit() directly on non-truncated lines, or Read() with narrower scope\n"
		     "; (e.g. \"emitter/<Name>/stage/<StageOrSimStage>\", \"emitter/<Name>/sim-stage/<Name>\", \"emitter/<Name>/renderer/<Name>\", \"system/user-vars\").\n"),
		TruncatedCount,
		FullChars,
		Body.Len(),
		MaxStringChars);

	Out.Dsl = Header + Body;
	return Out;
}

FGraphDslWriteResult UNiagaraDslToolset::Write(const FString& AssetPath, const FString& Dsl, const FString& Scope, bool bSave)
{
	using namespace UE::GraphDsl;

	TValueOrError<FGraphDslResult, FGraphDslError> Result =
		FGraphDslService::Get().Write(NiagaraDomain(), AssetPath, Dsl, Scope);
	if (Result.HasError())
	{
		const FString ErrStr = Result.GetError().FormatForModel();
		UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDslToolset::Write failed: %s"), *ErrStr);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(ErrStr);
		return FGraphDslWriteResult();
	}
	if (!IsSubDocumentScope(Scope) && !Result.GetValue().bDslMatchesInput && SyncDroppedTopLevelComments(AssetPath, Dsl, Result.GetValue().Dsl))
	{
		TValueOrError<FGraphDslResult, FGraphDslError> Refreshed =
			FGraphDslService::Get().Read(NiagaraDomain(), AssetPath, Scope, /*bIncludePositions=*/false);
		if (!Refreshed.HasError())
		{
			FGraphDslResult Val = Refreshed.StealValue();
			Val.bDslMatchesInput = Val.Dsl.Equals(Dsl, ESearchCase::CaseSensitive);
			Val.Warnings = Result.GetValue().Warnings;
			FGraphDslWriteResult Out = ToWriteResult(MoveTemp(Val));
			MaybeAutoSaveAfterWrite(AssetPath, bSave, Out);
			return Out;
		}
	}
	FGraphDslWriteResult Out = ToWriteResult(Result.StealValue());
	MaybeAutoSaveAfterWrite(AssetPath, bSave, Out);
	return Out;
}

FGraphDslWriteResult UNiagaraDslToolset::Edit(
	const FString& AssetPath,
	const TArray<FGraphDslTextReplacement>& Edits,
	const FString& Revision,
	const FString& Scope,
	bool bSave)
{
	using namespace UE::GraphDsl;

	const TArray<FDslTextEdit> CoreEdits = ToCoreEdits(Edits);
	TValueOrError<FGraphDslResult, FGraphDslError> Result =
		FGraphDslService::Get().Edit(NiagaraDomain(), AssetPath, CoreEdits, Revision, Scope);
	if (Result.HasError())
	{
		const FString ErrStr = Result.GetError().FormatForModel();
		UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDslToolset::Edit failed: %s"), *ErrStr);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(ErrStr);
		return FGraphDslWriteResult();
	}

	// Work around UE 5.9 GraphDslDiffPlanner.cpp:444 dropping top-level container `;` comment-only edits.
	if (!IsSubDocumentScope(Scope) && !Result.GetValue().bDslMatchesInput)
	{
		TValueOrError<FString, FDslTextEditError> RetryPatched = ApplyTextEdits(Result.GetValue().Dsl, CoreEdits);
		if (!RetryPatched.HasError() && SyncDroppedTopLevelComments(AssetPath, RetryPatched.GetValue(), Result.GetValue().Dsl))
		{
			TValueOrError<FGraphDslResult, FGraphDslError> Refreshed =
				FGraphDslService::Get().Read(NiagaraDomain(), AssetPath, Scope, /*bIncludePositions=*/false);
			if (!Refreshed.HasError())
			{
				FGraphDslResult Val = Refreshed.StealValue();
				Val.bDslMatchesInput = Val.Dsl.Equals(RetryPatched.GetValue(), ESearchCase::CaseSensitive);
				Val.Warnings = Result.GetValue().Warnings;
				FGraphDslWriteResult Out = ToWriteResult(MoveTemp(Val));
				MaybeAutoSaveAfterWrite(AssetPath, bSave, Out);
				return Out;
			}
		}
	}
	FGraphDslWriteResult Out = ToWriteResult(Result.StealValue());
	MaybeAutoSaveAfterWrite(AssetPath, bSave, Out);
	return Out;
}

FNiagaraDslCompileResult UNiagaraDslToolset::Compile(const FString& AssetPath, bool bWaitForGPUShaders, bool bForce)
{
	FNiagaraDslCompileResult OutResult;
	UObject* Asset = LoadObject<UObject>(nullptr, *AssetPath);
	if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
	{
		UE::GraphDsl::NiagaraDsl::Bridge::CompileSystemSynchronously(*System, bWaitForGPUShaders, bForce, OutResult);
		return OutResult;
	}
	if (UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Asset))
	{
		UE::GraphDsl::NiagaraDsl::Bridge::CompileStandaloneEmitterSynchronously(*Emitter, bWaitForGPUShaders, bForce, OutResult);
		return OutResult;
	}
	if (UNiagaraScript* Script = Cast<UNiagaraScript>(Asset))
	{
		UE::GraphDsl::NiagaraDsl::Bridge::CompileStandaloneScriptSynchronously(*Script, bForce, OutResult);
		return OutResult;
	}
	if (Cast<UNiagaraEffectType>(Asset)
		|| Cast<UNiagaraParameterCollection>(Asset)
		|| Cast<UNiagaraParameterCollectionInstance>(Asset)
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		|| Cast<UNiagaraDataChannelAsset>(Asset)
#endif
		)
	{
		OutResult.bSuccess = true;
		OutResult.Status = TEXT("UpToDate");
		return OutResult;
	}

	const UE::GraphDsl::FGraphDslError Err = UE::GraphDsl::FGraphDslError::Make(
		UE::GraphDsl::NiagaraDsl::ErrorCodes::InvalidAsset,
		UE::GraphDsl::EGraphDslErrorKind::BadArgs,
		FString::Printf(TEXT("Could not load a supported Niagara DSL asset (System/Emitter/Script/EffectType/ParameterCollection/ParameterCollectionInstance/DataChannelAsset) at '%s'."), *AssetPath));
	UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err.FormatForModel());
	return OutResult;
}

FString UNiagaraDslToolset::Docs()
{
	using namespace UE::GraphDsl;
	return GetCommonGrammarDocs() + TEXT("\n") + DialectDocsFor(NiagaraDomain());
}

FString UNiagaraDslToolset::Schema(const FString& AssetPath, const FString& NodeType)
{
	using namespace UE::GraphDsl;

	TValueOrError<FString, FGraphDslError> Result =
		FGraphDslService::Get().NodeSchema(NiagaraDomain(), AssetPath, NodeType);
	if (Result.HasError())
	{
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Result.GetError().FormatForModel());
		return FString();
	}
	return Result.StealValue();
}

FString UNiagaraDslToolset::Diff(const FString& OldAssetPath, const FString& NewAssetPath)
{
	using namespace UE::GraphDsl;

	TValueOrError<FGraphDslResult, FGraphDslError> OldRes =
		FGraphDslService::Get().Read(NiagaraDomain(), OldAssetPath, TEXT(""), /*bIncludePositions=*/false);
	if (OldRes.HasError())
	{
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(OldRes.GetError().FormatForModel());
		return FString();
	}

	TValueOrError<FGraphDslResult, FGraphDslError> NewRes =
		FGraphDslService::Get().Read(NiagaraDomain(), NewAssetPath, TEXT(""), /*bIncludePositions=*/false);
	if (NewRes.HasError())
	{
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(NewRes.GetError().FormatForModel());
		return FString();
	}

	return ComputeUnifiedLineDiff(OldRes.GetValue().Dsl, NewRes.GetValue().Dsl);
}

FString UNiagaraDslToolset::ExportToFile(const FString& AssetPath, const FString& FilePath)
{
	FString WrittenPath, Err;
	if (!UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().ExportAssetToFile(AssetPath, FilePath, WrittenPath, Err))
	{
		UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDslToolset::ExportToFile failed: %s"), *Err);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err);
		return FString();
	}
	return WrittenPath;
}

FGraphDslWriteResult UNiagaraDslToolset::ImportFromFile(const FString& FilePath, const FString& AssetPath, bool bCreateIfMissing, bool bSave)
{
	FGraphDslWriteResult OutRes;
	FString ResolvedAsset, Err;
	if (!UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().ImportFileToAsset(FilePath, AssetPath, bCreateIfMissing, OutRes, ResolvedAsset, Err))
	{
		UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDslToolset::ImportFromFile failed: %s"), *Err);
		UE::GraphDsl::NiagaraDsl::Compat::RaiseScriptError(Err);
		return FGraphDslWriteResult();
	}
	MaybeAutoSaveAfterWrite(ResolvedAsset, bSave, OutRes);
	return OutRes;
}

FNiagaraDslSaveResult UNiagaraDslToolset::SaveAssets(const TArray<FString>& AssetPaths, bool bExportDsl)
{
	FNiagaraDslSaveResult Out;
	UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().SaveAssetsBatch(
		AssetPaths,
		bExportDsl,
		Out.SavedAssets,
		Out.ExportedDslFiles,
		Out.Errors);
	Out.SavedCount = Out.SavedAssets.Num();
	Out.bSuccess = Out.Errors.IsEmpty();
	return Out;
}

FNiagaraDslDiskSyncResult UNiagaraDslToolset::SyncFolderToDisk(const FString& ContentFolder, const FString& DiskFolder)
{
	FNiagaraDslDiskSyncResult Out;
	UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().SyncFolderToDisk(ContentFolder, DiskFolder, Out.Files, Out.Errors);
	Out.ExportedCount = Out.Files.Num();
	Out.bSuccess = Out.Errors.IsEmpty();
	return Out;
}

FString UNiagaraDslToolset::SetDiskSyncOptions(bool bAutoExportOnAssetSave, bool bAutoImportOnDiskChange, const FString& MirrorRootDir)
{
	UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync& Sync = UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get();
	Sync.SetSyncOptions(bAutoExportOnAssetSave, bAutoImportOnDiskChange, MirrorRootDir);
	return FString::Printf(TEXT("MirrorRoot=%s | AutoExportOnSave=%s | AutoImportOnDiskChange=%s"),
		*Sync.GetMirrorRootAbsPath(),
		bAutoExportOnAssetSave ? TEXT("true") : TEXT("false"),
		bAutoImportOnDiskChange ? TEXT("true") : TEXT("false"));
}
