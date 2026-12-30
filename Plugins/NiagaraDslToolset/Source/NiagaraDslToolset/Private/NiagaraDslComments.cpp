#include "NiagaraDslComments.h"
#include "NiagaraDslCompat.h"

#include "EdGraph/EdGraphNode.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterEditorData.h"
#include "NiagaraMessages.h"
#include "NiagaraScript.h"
#include "NiagaraStackEditorData.h"
#include "NiagaraSystem.h"
#include "NiagaraSystemEditorData.h"
#include "UObject/MetaData.h"
#include "UObject/Package.h"

namespace UE::GraphDsl::NiagaraDsl::Comments
{
	namespace
	{
		const FName ScriptCommentMetaKey(TEXT("NiagaraDsl.Comment"));
	}

	FString ExtractFormComment(const FDslForm& Form)
	{
		TArray<FString> Lines;
		Lines.Reserve(Form.LeadingCommentLines.Num() + (Form.TrailingComment.IsEmpty() ? 0 : 1));
		for (const FString& Raw : Form.LeadingCommentLines)
		{
			FString Trimmed = Raw;
			Trimmed.TrimStartAndEndInline();
			if (!Trimmed.IsEmpty())
			{
				Lines.Add(MoveTemp(Trimmed));
			}
		}
		if (!Form.TrailingComment.IsEmpty())
		{
			FString Trimmed = Form.TrailingComment;
			Trimmed.TrimStartAndEndInline();
			if (!Trimmed.IsEmpty())
			{
				Lines.Add(MoveTemp(Trimmed));
			}
		}
		return FString::Join(Lines, TEXT("\n"));
	}

	void AttachFormComment(FDslForm& Form, const FString& Comment)
	{
		if (Comment.IsEmpty())
		{
			return;
		}
		FString Normalized = Comment;
		Normalized.ReplaceInline(TEXT("\r\n"), TEXT("\n"));
		Normalized.ReplaceInline(TEXT("\r"), TEXT("\n"));

		TArray<FString> Lines;
		Normalized.ParseIntoArray(Lines, TEXT("\n"), /*bCullEmpty=*/false);
		for (FString& Line : Lines)
		{
			Line.TrimStartAndEndInline();
			if (!Line.IsEmpty())
			{
				Form.LeadingCommentLines.Add(MoveTemp(Line));
			}
		}
	}

	bool FormsEqualWithComments(const FDslForm& A, const FDslForm& B, bool bIgnoreMetaKeywords)
	{
		if (!A.Equals(B, bIgnoreMetaKeywords))
		{
			return false;
		}
		if (A.LeadingCommentLines != B.LeadingCommentLines || A.TrailingComment != B.TrailingComment)
		{
			return false;
		}
		if (A.Items.Num() != B.Items.Num())
		{
			return false;
		}
		for (int32 i = 0; i < A.Items.Num(); ++i)
		{
			if (!FormsEqualWithComments(A.Items[i], B.Items[i], bIgnoreMetaKeywords))
			{
				return false;
			}
		}
		return true;
	}

	UNiagaraStackEditorData* GetSystemStackEditorData(const UNiagaraSystem& System)
	{
#if WITH_EDITORONLY_DATA
		if (UNiagaraSystemEditorData* SysEd = Cast<UNiagaraSystemEditorData>(const_cast<UNiagaraSystem&>(System).GetEditorData()))
		{
			return &SysEd->GetStackEditorData();
		}
#endif
		return nullptr;
	}

	UNiagaraStackEditorData* GetEmitterStackEditorData(const FVersionedNiagaraEmitterData& EmitterData)
	{
#if WITH_EDITORONLY_DATA
		if (UNiagaraEmitterEditorData* EmitEd = Cast<UNiagaraEmitterEditorData>(const_cast<FVersionedNiagaraEmitterData&>(EmitterData).GetEditorData()))
		{
			return &EmitEd->GetStackEditorData();
		}
#endif
		return nullptr;
	}

	FString ReadStackComment(const UNiagaraStackEditorData* StackData, const FString& Key)
	{
		if (!StackData || Key.IsEmpty())
		{
			return FString();
		}
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		if (TOptional<FNiagaraStackNoteData> Note = const_cast<UNiagaraStackEditorData*>(StackData)->GetStackNote(Key))
		{
			return Note->Message.ToString();
		}
#else
		if (UPackage* Pkg = StackData->GetOutermost())
		{
			if (UMetaData* Meta = Pkg->GetMetaData())
			{
				const FString Val = Meta->GetValue(StackData, FName(*Key));
				if (!Val.IsEmpty())
				{
					return Val;
				}
			}
		}
#endif
		return FString();
	}

	void WriteStackComment(UNiagaraStackEditorData* StackData, const FString& Key, const FString& Comment)
	{
		if (!StackData || Key.IsEmpty())
		{
			return;
		}
		const FString Existing = ReadStackComment(StackData, Key);
		if (Existing == Comment)
		{
			return;
		}
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		StackData->Modify();
		if (Comment.IsEmpty())
		{
			if (StackData->HasStackNote(Key))
			{
				StackData->DeleteStackNote(Key);
			}
		}
		else
		{
			FNiagaraStackNoteData Note;
			Note.MessageHeader = FText::GetEmpty();
			Note.Message = FText::FromString(Comment);
			Note.bInlineNote = true;
			StackData->AddOrReplaceStackNote(Key, Note, /*bBroadcast=*/false);
		}
#else
		if (UPackage* Pkg = StackData->GetOutermost())
		{
			if (UMetaData* Meta = Pkg->GetMetaData())
			{
				Meta->Modify();
				StackData->Modify();
				if (Comment.IsEmpty())
				{
					Meta->RemoveValue(StackData, FName(*Key));
				}
				else
				{
					Meta->SetValue(StackData, FName(*Key), *Comment);
				}
			}
		}
#endif
	}

	FString ReadNodeComment(const UEdGraphNode* Node)
	{
		return Node ? Node->NodeComment : FString();
	}

	void WriteNodeComment(UEdGraphNode* Node, const FString& Comment)
	{
		if (!Node || Node->NodeComment == Comment)
		{
			return;
		}
		Node->Modify();
		Node->NodeComment = Comment;
		Node->bCommentBubbleVisible = !Comment.IsEmpty();
	}

	FString ReadScriptComment(const UNiagaraScript* Script)
	{
#if WITH_EDITORONLY_DATA
		if (Script)
		{
			if (const FVersionedNiagaraScriptData* Data = Script->GetLatestScriptData())
			{
				if (const FString* Found = Data->ScriptMetaData.Find(ScriptCommentMetaKey))
				{
					return *Found;
				}
			}
		}
#endif
		return FString();
	}

	void WriteScriptComment(UNiagaraScript* Script, const FString& Comment)
	{
#if WITH_EDITORONLY_DATA
		if (!Script)
		{
			return;
		}
		if (FVersionedNiagaraScriptData* Data = Script->GetLatestScriptData())
		{
			const FString Existing = Data->ScriptMetaData.FindRef(ScriptCommentMetaKey);
			if (Existing == Comment)
			{
				return;
			}
			Script->Modify();
			if (Comment.IsEmpty())
			{
				Data->ScriptMetaData.Remove(ScriptCommentMetaKey);
			}
			else
			{
				Data->ScriptMetaData.Add(ScriptCommentMetaKey, Comment);
			}
		}
#endif
	}

	FString ReadObjectMetaComment(const UObject* Object)
	{
#if WITH_EDITORONLY_DATA
		if (Object)
		{
			if (UPackage* Pkg = Object->GetOutermost())
			{
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 6)
				return Pkg->GetMetaData().GetValue(Object, ScriptCommentMetaKey);
#else
				if (UMetaData* Meta = Pkg->GetMetaData())
				{
					return Meta->GetValue(Object, ScriptCommentMetaKey);
				}
#endif
			}
		}
#endif
		return FString();
	}

	void WriteObjectMetaComment(UObject* Object, const FString& Comment)
	{
#if WITH_EDITORONLY_DATA
		if (!Object)
		{
			return;
		}
		if (UPackage* Pkg = Object->GetOutermost())
		{
			const FString Existing = ReadObjectMetaComment(Object);
			if (Existing == Comment)
			{
				return;
			}
			Pkg->Modify();
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 6)
			FMetaData& Meta = Pkg->GetMetaData();
			if (Comment.IsEmpty())
			{
				Meta.RemoveValue(Object, ScriptCommentMetaKey);
			}
			else
			{
				Meta.SetValue(Object, ScriptCommentMetaKey, *Comment);
			}
#else
			if (UMetaData* Meta = Pkg->GetMetaData())
			{
				if (Comment.IsEmpty())
				{
					Meta->RemoveValue(Object, ScriptCommentMetaKey);
				}
				else
				{
					Meta->SetValue(Object, ScriptCommentMetaKey, *Comment);
				}
			}
#endif
		}
#endif
	}

	FString KeySystem()
	{
		return TEXT("NiagaraDsl:System");
	}

	FString KeyEmitter()
	{
		return TEXT("NiagaraDsl:Emitter");
	}

	FString KeyStatelessEmitter(const FGuid& HandleId)
	{
		return FString::Printf(TEXT("NiagaraDsl:StatelessEmitter:%s"), *HandleId.ToString(EGuidFormats::Digits));
	}

	FString KeyStage(const FString& StageName)
	{
		return FString::Printf(TEXT("NiagaraDsl:Stage:%s"), *StageName);
	}

	FString KeyEventHandler(const FGuid& UsageId)
	{
		return FString::Printf(TEXT("NiagaraDsl:EventHandler:%s"), *UsageId.ToString(EGuidFormats::Digits));
	}

	FString KeySimStage(const FGuid& MergeId)
	{
		return FString::Printf(TEXT("NiagaraDsl:SimStage:%s"), *MergeId.ToString(EGuidFormats::Digits));
	}

	FString KeyRenderer(const FString& RendererName)
	{
		return FString::Printf(TEXT("NiagaraDsl:Renderer:%s"), *RendererName);
	}

	FString KeyStatelessSpawnInfo(const FGuid& HandleId, int32 Index)
	{
		return FString::Printf(TEXT("NiagaraDsl:StatelessSpawn:%s:%d"), *HandleId.ToString(EGuidFormats::Digits), Index);
	}

	FString KeyStatelessModule(const FGuid& HandleId, int32 Index)
	{
		return FString::Printf(TEXT("NiagaraDsl:StatelessMod:%s:%d"), *HandleId.ToString(EGuidFormats::Digits), Index);
	}
}
