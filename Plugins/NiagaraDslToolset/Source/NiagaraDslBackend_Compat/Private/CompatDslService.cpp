#include "GraphDsl/GraphDslService.h"
#include "GraphDsl/DslFormatter.h"
#include "GraphDsl/DslNames.h"
#include "GraphDsl/DslParser.h"
#include "GraphDsl/GraphDslLowerKit.h"

#include "Editor.h"
#include "Editor/Transactor.h"
#include "Misc/SecureHash.h"
#include "UObject/UObjectGlobals.h"

namespace UE::GraphDsl
{
	namespace
	{
		FString ComputeRevisionHash(const FString& CanonicalDsl)
		{
			FTCHARToUTF8 Utf8(*CanonicalDsl);
			uint8 Digest[FSHA1::DigestSize];
			FSHA1::HashBuffer(Utf8.Get(), Utf8.Length(), Digest);
			FString Hex = BytesToHex(Digest, FSHA1::DigestSize).ToLower();
			return Hex.Left(10);
		}

		FString MakeSessionKey(const FString& AssetPath, const FString& Scope)
		{
			return AssetPath.ToLower() + TEXT("|") + Names::CanonicalScope(Scope).ToLower();
		}

		UObject* ResolveDomainAsset(IGraphDslDomain& Domain, const FString& AssetPath, FGraphDslError& OutError)
		{
			if (AssetPath.IsEmpty())
			{
				OutError = FGraphDslError::Make(ErrorCodes::BadArgs, EGraphDslErrorKind::BadArgs, TEXT("AssetPath must not be empty."));
				return nullptr;
			}
			UObject* Asset = StaticLoadObject(UObject::StaticClass(), nullptr, *AssetPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
			if (!Asset)
			{
				OutError = FGraphDslError::Make(
					ErrorCodes::AssetNotFound,
					EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Could not load asset '%s'."), *AssetPath));
				return nullptr;
			}
			const FGraphDslDomainInfo& Info = Domain.GetInfo();
			bool bMatchesClass = Info.AssetClasses.IsEmpty();
			for (UClass* Allowed : Info.AssetClasses)
			{
				if (Allowed && Asset->IsA(Allowed))
				{
					bMatchesClass = true;
					break;
				}
			}
			if (!bMatchesClass)
			{
				OutError = FGraphDslError::Make(
					ErrorCodes::WrongAssetClass,
					EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Asset '%s' of class '%s' is not supported by domain '%s'."),
						*AssetPath, *Asset->GetClass()->GetName(), *Info.DomainName.ToString()));
				return nullptr;
			}
			return Asset;
		}

		FDslFormatOptions MakeFormatOptions(const IGraphDslDomain& Domain)
		{
			FDslFormatOptions Opts;
			Opts.DisplayBlockHeads = Domain.GetInfo().DisplayBlockHeads;
			return Opts;
		}

		struct FCompatTransactionGuard
		{
			FString Context;
			int32 TransactionIndex = INDEX_NONE;
			bool bActive = false;

			void Begin(const FString& InContext, const FText& Description)
			{
				Context = InContext;
				if (GEditor && GEditor->Trans)
				{
					TransactionIndex = GEditor->BeginTransaction(*Context, Description, nullptr);
					bActive = (TransactionIndex != INDEX_NONE);
				}
			}

			void Commit()
			{
				if (bActive && GEditor)
				{
					GEditor->EndTransaction();
					bActive = false;
				}
			}

			void Rollback()
			{
				if (bActive && GEditor)
				{
					GEditor->EndTransaction();
					bActive = false;

					if (GEditor->Trans)
					{
						const int32 QueueLen = GEditor->Trans->GetQueueLength();
						const int32 UndoCount = GEditor->Trans->GetUndoCount();
						const int32 TopIdx = QueueLen - UndoCount - 1;
						if (TopIdx >= 0)
						{
							if (const FTransaction* TopTrans = GEditor->Trans->GetTransaction(TopIdx))
							{
								if (FString(TopTrans->GetContext().Context).Equals(Context, ESearchCase::CaseSensitive))
								{
									GEditor->UndoTransaction(/*bCanRedo=*/false);
								}
							}
						}
					}
				}
			}

			~FCompatTransactionGuard()
			{
				if (bActive)
				{
					Rollback();
				}
			}
		};

		bool ContainsDeleteMetaRecursive(const FDslForm& Form)
		{
			if (Form.IsMetaKeyword() && Form.MetaName().Equals(TEXT("delete"), ESearchCase::IgnoreCase))
			{
				return true;
			}
			for (const FDslForm& Child : Form.Items)
			{
				if (ContainsDeleteMetaRecursive(Child))
				{
					return true;
				}
			}
			return false;
		}
	} // anonymous namespace

	bool ExtractTombstones(
		TArray<FDslForm>& Forms,
		const FGraphDslDomainInfo& Info,
		TArray<FGraphDslTombstone>& OutTombstones,
		FGraphDslError& OutError)
	{
		OutTombstones.Reset();
		TArray<FDslForm> Remaining;
		Remaining.Reserve(Forms.Num());

		for (FDslForm& Form : Forms)
		{
			// Exact top-level tombstone: (Head Name :!delete)
			if (Form.Kind == EDslFormKind::List && Form.Items.Num() == 3
				&& Form.Items[2].IsMetaKeyword() && Form.Items[2].MetaName().Equals(TEXT("delete"), ESearchCase::IgnoreCase))
			{
				const FString Head = Form.Head();
				FString MatchedHead;
				for (const FString& Allowed : Info.ContainerHeads)
				{
					if (Head.Equals(Allowed, ESearchCase::IgnoreCase))
					{
						MatchedHead = Allowed;
						break;
					}
				}
				if (MatchedHead.IsEmpty() || (Form.Items[1].Kind != EDslFormKind::Symbol && Form.Items[1].Kind != EDslFormKind::String))
				{
					OutError = FGraphDslError::Make(
						ErrorCodes::InvalidTombstone,
						EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Invalid :!delete tombstone %s."), *DescribeForm(Form)),
						FString(),
						Form.Line);
					return false;
				}
				OutTombstones.Add(FGraphDslTombstone{ MatchedHead, Form.Items[1].StringValue, Form.Line });
				continue;
			}

			// Reject stray :!delete unless dialect opts into bStatementDeleteForms for exact (Head :!delete).
			if (!Info.bStatementDeleteForms && ContainsDeleteMetaRecursive(Form))
			{
				OutError = FGraphDslError::Make(
					ErrorCodes::InvalidTombstone,
					EGraphDslErrorKind::BadArgs,
					TEXT("Misplaced :!delete marker; use top-level (head `Name` :!delete)."),
					FString(),
					Form.Line);
				return false;
			}

			Remaining.Add(MoveTemp(Form));
		}

		Forms = MoveTemp(Remaining);
		return true;
	}

	FGraphDslService& FGraphDslService::Get()
	{
		static FGraphDslService Instance;
		return Instance;
	}

	TValueOrError<FGraphDslResult, FGraphDslError> FGraphDslService::Read(
		IGraphDslDomain& Domain,
		const FString& AssetPath,
		const FString& Scope,
		bool bIncludePositions)
	{
		FGraphDslError Error;
		UObject* Asset = ResolveDomainAsset(Domain, AssetPath, Error);
		if (!Asset)
		{
			return MakeError(MoveTemp(Error));
		}

		const FString CanonScope = Names::CanonicalScope(Scope);
		TArray<FDslForm> Forms;
		if (!Domain.Raise(Asset, CanonScope, Forms, Error))
		{
			return MakeError(MoveTemp(Error));
		}

		TArray<FDslForm> DisplayForms = Forms;
		if (!bIncludePositions)
		{
			RemoveMetaKeywordPairs(DisplayForms, TEXT("pos"));
		}

		const FString CanonicalDsl = FormatDslDocument(DisplayForms, MakeFormatOptions(Domain));
		const FString Revision = ComputeRevisionHash(CanonicalDsl);

		const FString Key = MakeSessionKey(Asset->GetPathName(), CanonScope);
		FGraphDslSession& Session = Sessions.FindOrAdd(Key);
		Session.AssetPath = Asset->GetPathName();
		Session.Scope = CanonScope;
		Session.Revision = Revision;
		Session.LastDsl = CanonicalDsl;
		Session.BaselineForms = MoveTemp(Forms);
		Session.ChangeCounter = Domain.GetChangeCounter(Asset);

		FGraphDslResult Res;
		Res.Dsl = CanonicalDsl;
		Res.Revision = Revision;
		return MakeValue(MoveTemp(Res));
	}

	TValueOrError<FGraphDslResult, FGraphDslError> FGraphDslService::Write(
		IGraphDslDomain& Domain,
		const FString& AssetPath,
		const FString& Dsl,
		const FString& Scope)
	{
		FGraphDslError Error;
		UObject* Asset = ResolveDomainAsset(Domain, AssetPath, Error);
		if (!Asset)
		{
			return MakeError(MoveTemp(Error));
		}

		TArray<FDslDanglingComment> Dangling;
		TValueOrError<TArray<FDslForm>, FDslParseError> Parsed = FDslParser::Parse(Dsl, &Dangling);
		if (Parsed.HasError())
		{
			const FDslParseError& PE = Parsed.GetError();
			return MakeError(FGraphDslError::Make(
				ErrorCodes::ParseError,
				EGraphDslErrorKind::Parse,
				PE.Message,
				PE.Token,
				PE.Line));
		}

		TArray<FDslForm> Forms = MoveTemp(Parsed.GetValue());
		TArray<FGraphDslTombstone> Tombstones;
		if (!ExtractTombstones(Forms, Domain.GetInfo(), Tombstones, Error))
		{
			return MakeError(MoveTemp(Error));
		}

		const FString CanonScope = Names::CanonicalScope(Scope);
		TArray<FString> Warnings;
		for (const FDslDanglingComment& Dropped : Dangling)
		{
			Warnings.Add(DanglingCommentWarning(Dropped));
		}

		const FString TxContext = FString::Printf(TEXT("GraphDsl.Write.%s"), *FGuid::NewGuid().ToString(EGuidFormats::Short));
		FCompatTransactionGuard Tx;
		Tx.Begin(TxContext, FText::FromString(FString::Printf(TEXT("NiagaraDsl Write %s"), *Asset->GetName())));

		Domain.BeginMutation(Asset, CanonScope);

		bool bMutatedOk = true;
		for (const FGraphDslTombstone& Tombstone : Tombstones)
		{
			const EGraphDslDeleteEntry DelRes = Domain.DeleteEntry(Asset, CanonScope, Tombstone.Head, Tombstone.Name, Error);
			if (DelRes == EGraphDslDeleteEntry::NotFound)
			{
				Warnings.Add(FString::Printf(TEXT("(%s `%s` :!delete): entry not found; already absent."), *Tombstone.Head, *Tombstone.Name));
			}
			else if (DelRes == EGraphDslDeleteEntry::Failed || DelRes == EGraphDslDeleteEntry::NotSupported)
			{
				bMutatedOk = false;
				break;
			}
		}

		if (bMutatedOk && (!Forms.IsEmpty() || Tombstones.IsEmpty()))
		{
			bMutatedOk = Domain.Lower(Asset, CanonScope, Forms, Warnings, Error);
		}

		if (bMutatedOk)
		{
			Domain.TakeMutationWarnings(Asset, Warnings);
			bMutatedOk = Domain.VerifyAfterMutation(Asset, CanonScope, Error);
		}

		Domain.EndMutation(Asset, CanonScope, bMutatedOk);

		if (!bMutatedOk)
		{
			Tx.Rollback();
			return MakeError(MoveTemp(Error));
		}

		// Canonical readback before commit; failure rolls back cleanly.
		TArray<FDslForm> PostForms;
		if (!Domain.Raise(Asset, CanonScope, PostForms, Error))
		{
			Tx.Rollback();
			return MakeError(MoveTemp(Error));
		}

		Tx.Commit();

		TArray<FDslForm> DisplayForms = PostForms;
		RemoveMetaKeywordPairs(DisplayForms, TEXT("pos"));
		const FString CanonicalDsl = FormatDslDocument(DisplayForms, MakeFormatOptions(Domain));
		const FString Revision = ComputeRevisionHash(CanonicalDsl);

		const FString Key = MakeSessionKey(Asset->GetPathName(), CanonScope);
		FGraphDslSession& Session = Sessions.FindOrAdd(Key);
		Session.AssetPath = Asset->GetPathName();
		Session.Scope = CanonScope;
		Session.Revision = Revision;
		Session.LastDsl = CanonicalDsl;
		Session.BaselineForms = MoveTemp(PostForms);
		Session.ChangeCounter = Domain.GetChangeCounter(Asset);

		FGraphDslResult Res;
		Res.Dsl = CanonicalDsl;
		Res.Revision = Revision;
		Res.Warnings = MoveTemp(Warnings);
		Res.bDslMatchesInput = CanonicalDsl.Equals(Dsl, ESearchCase::CaseSensitive);
		return MakeValue(MoveTemp(Res));
	}

	TValueOrError<FGraphDslResult, FGraphDslError> FGraphDslService::Edit(
		IGraphDslDomain& Domain,
		const FString& AssetPath,
		const TArray<FDslTextEdit>& Edits,
		const FString& Revision,
		const FString& Scope)
	{
		FGraphDslError Error;
		UObject* Asset = ResolveDomainAsset(Domain, AssetPath, Error);
		if (!Asset)
		{
			return MakeError(MoveTemp(Error));
		}

		const FString CanonScope = Names::CanonicalScope(Scope);
		const FString Key = MakeSessionKey(Asset->GetPathName(), CanonScope);
		FGraphDslSession* Session = Sessions.Find(Key);
		if (!Session || !Session->Revision.Equals(Revision, ESearchCase::CaseSensitive))
		{
			return MakeError(FGraphDslError::Make(
				ErrorCodes::StaleRevision,
				EGraphDslErrorKind::StaleRevision,
				FString::Printf(TEXT("Revision '%s' does not match the latest session for '%s' (scope '%s'); call Read first."),
					*Revision, *AssetPath, *CanonScope)));
		}

		// Verify live asset hasn't drifted since the recorded session.
		const uint64 LiveCounter = Domain.GetChangeCounter(Asset);
		if (LiveCounter != 0 && LiveCounter != Session->ChangeCounter)
		{
			return MakeError(FGraphDslError::Make(
				ErrorCodes::StaleRevision,
				EGraphDslErrorKind::StaleRevision,
				TEXT("Asset changed outside NiagaraDsl since the last Read/Write; call Read to refresh Revision.")));
		}
		if (LiveCounter == 0)
		{
			TArray<FDslForm> CheckForms;
			if (Domain.Raise(Asset, CanonScope, CheckForms, Error))
			{
				RemoveMetaKeywordPairs(CheckForms, TEXT("pos"));
				const FString LiveHash = ComputeRevisionHash(FormatDslDocument(CheckForms, MakeFormatOptions(Domain)));
				if (!LiveHash.Equals(Revision, ESearchCase::CaseSensitive))
				{
					return MakeError(FGraphDslError::Make(
						ErrorCodes::StaleRevision,
						EGraphDslErrorKind::StaleRevision,
						TEXT("Asset content drifted from Revision; call Read to refresh.")));
				}
			}
		}

		TValueOrError<FString, FDslTextEditError> Patched = ApplyTextEdits(Session->LastDsl, Edits);
		if (Patched.HasError())
		{
			const FDslTextEditError& EE = Patched.GetError();
			return MakeError(FGraphDslError::Make(EE.ErrorCode, EGraphDslErrorKind::BadArgs, EE.Message));
		}

		return Write(Domain, AssetPath, Patched.GetValue(), CanonScope);
	}

	TValueOrError<FString, FGraphDslError> FGraphDslService::NodeSchema(
		IGraphDslDomain& Domain,
		const FString& AssetPath,
		const FString& NodeType)
	{
		FGraphDslError Error;
		UObject* Asset = ResolveDomainAsset(Domain, AssetPath, Error);
		if (!Asset)
		{
			return MakeError(MoveTemp(Error));
		}

		FString CleanType = Names::DecodeSegment(NodeType.TrimStartAndEnd());
		FGraphDslNodeSchema Schema;
		if (!Domain.GetNodeSchema(Asset, CleanType, Schema, Error))
		{
			return MakeError(MoveTemp(Error));
		}
		return MakeValue(MoveTemp(Schema.SchemaDslText));
	}
}
