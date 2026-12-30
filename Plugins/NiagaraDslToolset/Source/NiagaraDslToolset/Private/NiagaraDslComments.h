#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"

class UEdGraphNode;
class UNiagaraEmitter;
class UNiagaraScript;
class UNiagaraStackEditorData;
class UNiagaraSystem;
struct FVersionedNiagaraEmitterData;

namespace UE::GraphDsl::NiagaraDsl::Comments
{
	/**
	 * Extracts persistent comment text from a parsed DSL form (combining any LeadingCommentLines
	 * and TrailingComment, trimmed, joined with '\n'). Returns empty string if no comment is present.
	 */
	FString ExtractFormComment(const FDslForm& Form);

	/**
	 * Attaches persistent comment text as canonical LeadingCommentLines on a raised DSL form.
	 * Empty comments are a no-op.
	 */
	void AttachFormComment(FDslForm& Form, const FString& Comment);

	/**
	 * Deep structural + comment equality check for FDslForm trees (FDslForm::Equals intentionally
	 * ignores comments; use this when deciding whether a sibling emitter/entry can be skipped).
	 */
	bool FormsEqualWithComments(const FDslForm& A, const FDslForm& B, bool bIgnoreMetaKeywords = false);

	/** Returns the UNiagaraStackEditorData for a System (nullable). */
	UNiagaraStackEditorData* GetSystemStackEditorData(const UNiagaraSystem& System);

	/** Returns the UNiagaraStackEditorData for an Emitter's versioned data (nullable). */
	UNiagaraStackEditorData* GetEmitterStackEditorData(const FVersionedNiagaraEmitterData& EmitterData);

	/** Reads a persistent non-compiled comment stored in UNiagaraStackEditorData under Key. */
	FString ReadStackComment(const UNiagaraStackEditorData* StackData, const FString& Key);

	/** Writes or clears a persistent non-compiled comment in UNiagaraStackEditorData (transactional). */
	void WriteStackComment(UNiagaraStackEditorData* StackData, const FString& Key, const FString& Comment);

	/** Reads UEdGraphNode::NodeComment (never hashed or compiled by Niagara). */
	FString ReadNodeComment(const UEdGraphNode* Node);

	/** Writes or clears UEdGraphNode::NodeComment (transactional, never compiled). */
	void WriteNodeComment(UEdGraphNode* Node, const FString& Comment);

	/** Reads persistent non-compiled comment on a UNiagaraScript (ScratchPad or standalone asset). */
	FString ReadScriptComment(const UNiagaraScript* Script);

	/** Writes or clears persistent non-compiled comment on a UNiagaraScript (transactional). */
	void WriteScriptComment(UNiagaraScript* Script, const FString& Comment);

	/** Reads persistent non-compiled comment stored in package metadata for standalone support assets (EffectType / ParameterCollection). */
	FString ReadObjectMetaComment(const UObject* Object);

	/** Writes or clears persistent non-compiled comment in package metadata (transactional). */
	void WriteObjectMetaComment(UObject* Object, const FString& Comment);

	/** Deterministic stack note keys for Niagara DSL structural sections. */
	FString KeySystem();
	FString KeyEmitter();
	FString KeyStatelessEmitter(const FGuid& HandleId);
	FString KeyStage(const FString& StageName);
	FString KeyEventHandler(const FGuid& UsageId);
	FString KeySimStage(const FGuid& MergeId);
	FString KeyRenderer(const FString& RendererName);
	FString KeyStatelessSpawnInfo(const FGuid& HandleId, int32 Index);
	FString KeyStatelessModule(const FGuid& HandleId, int32 Index);
}
