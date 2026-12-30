#pragma once

#include "CoreMinimal.h"
#include "NiagaraDslCompat.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslPropertyCodec.h"
#include "NiagaraCommon.h"
#include "NiagaraEmitter.h"
#if WITH_NIAGARA_STATELESS
#include "NiagaraEmitterBase.h"
#endif
#include "NiagaraTypes.h"
#include "NiagaraVariant.h"

class UNiagaraDataInterface;
class UNiagaraDataInterfaceCurve;
class UNiagaraDataInterfaceColorCurve;
class UNiagaraStackFunctionInput;

namespace UE::GraphDsl::NiagaraDsl::Codec
{
	/**
	 * Builds GraphDsl property codec hooks tailored for Niagara:
	 * - FNiagaraVariableAttributeBinding -> concise backticked attribute name + SetValue/CacheValues
	 * - Single-precision Niagara math types (FVector2f/3f/4f, FQuat4f, FNiagaraPosition, FLinearColor,
	 *   FNiagaraFloat/Int32/Bool) -> compact array/scalar forms
	 */
#if WITH_NIAGARA_STATELESS
	using FNiagaraEmitterContext = FVersionedNiagaraEmitterBase;
#else
	using FNiagaraEmitterContext = FVersionedNiagaraEmitter;
#endif

	Props::FDslPropertyCodecHooks BuildNiagaraPropertyCodecHooks(
		const FNiagaraEmitterContext& ContextEmitter = FNiagaraEmitterContext(),
		ENiagaraRendererSourceDataMode SourceMode = ENiagaraRendererSourceDataMode::Particles,
		bool bStaticIntParamBinding = false);

	/** Maps friendly DSL type strings ("Float", "Vector", "MaterialInterface", "/Script/...") <-> FNiagaraTypeDefinition. */
	bool TypeNameToNiagaraTypeDef(const FString& TypeName, FNiagaraTypeDefinition& OutTypeDef, FString& OutError);
	FString NiagaraTypeDefToTypeName(const FNiagaraTypeDefinition& TypeDef);

	/** Encodes/decodes raw local bytes (primitives, enums, custom structs) <-> FDslForm. */
	bool RaiseBytesValue(const FNiagaraTypeDefinition& TypeDef, const uint8* Data, int32 Size, FDslForm& OutForm);
	bool LowerBytesValue(const FNiagaraTypeDefinition& TypeDef, const FDslForm& Form, TArray<uint8>& OutBytes, FString& OutError);

	/** Parses an (object "/Path.Asset"), (object null), "/Path.Asset", or null form and validates IsA(ExpectedClass). */
	bool ParseObjectForm(const FDslForm& Form, UClass* ExpectedClass, UObject*& OutObject, FString& OutError);

	/** Encodes/decodes a FNiagaraVariant (used by User Variables) <-> FDslForm. */
	bool RaiseVariantValue(const FNiagaraTypeDefinition& TypeDef, const FNiagaraVariant& Variant, FDslForm& OutForm);
	bool LowerVariantValue(const FNiagaraTypeDefinition& TypeDef, const FDslForm& Form, FNiagaraVariant& OutVariant, FString& OutError);

	/** Lowers (curve ...), (color-curve ...), or (di ...) onto TargetDI, firing PostEditChangeProperty and UpdateLUT(). */
	bool LowerDataInterfaceForm(
		UNiagaraDataInterface& TargetDI,
		const FDslForm& Form,
		bool bResetOmittedToCDO,
		FString& OutError);

	/** Encodes a SetParameters default value string from a DSL literal form (for AddParameterModuleToStack). */
	bool LowerDefaultValueString(const FNiagaraTypeDefinition& TypeDef, const FDslForm& Form, FString& OutDefaultString, FString& OutError);

	/** Returns true if a UNiagaraStackFunctionInput matches its default (safely bypassing ObjectAsset CanReset bug). */
	bool IsStackInputAtDefault(UNiagaraStackFunctionInput& Input);

	/** Raises a UNiagaraStackFunctionInput's active value (Local, Enum, Link, Dynamic, HLSL, Object, Curve, ColorCurve, DI) to FDslForm. */
	bool RaiseStackInputValue(UNiagaraStackFunctionInput& Input, FDslForm& OutForm, FString& OutError);

	/**
	 * Lowers an FDslForm value onto a UNiagaraStackFunctionInput.
	 * Handles multi-pass dynamic input child recursion, safe ObjectAsset cross-mode writing,
	 * safe DI copy-before-merge, and Curve/ColorCurve authoring with mandatory UpdateLUT().
	 */
	bool LowerStackInputValue(UNiagaraStackFunctionInput& Input, const FDslForm& ValueForm, FString& OutError);

	/** Raises a UNiagaraDataInterface (Curve, ColorCurve, or generic DI) to FDslForm. */
	bool RaiseDataInterfaceValue(UNiagaraDataInterface& DI, FDslForm& OutForm);

	/** Lowers a (curve ...) or (color-curve ...) form directly onto a Curve DI and calls UpdateLUT(). */
	bool LowerFloatCurveForm(UNiagaraDataInterfaceCurve& CurveDI, const FDslForm& Form, FString& OutError);
	bool LowerColorCurveForm(UNiagaraDataInterfaceColorCurve& ColorCurveDI, const FDslForm& Form, FString& OutError);
}
