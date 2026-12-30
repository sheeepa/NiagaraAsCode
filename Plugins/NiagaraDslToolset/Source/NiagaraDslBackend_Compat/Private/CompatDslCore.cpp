#include "GraphDsl/DslForm.h"
#include "GraphDsl/DslFormatter.h"
#include "GraphDsl/DslNames.h"
#include "GraphDsl/DslParser.h"
#include "GraphDsl/DslTextEdits.h"
#include "GraphDsl/DslValueForms.h"
#include "GraphDsl/GraphDslDocs.h"
#include "GraphDsl/GraphDslDomain.h"
#include "GraphDsl/GraphDslError.h"
#include "GraphDsl/GraphDslLowerKit.h"
#include "GraphDsl/GraphDslVocabulary.h"

#include "Containers/Set.h"
#include "Misc/StringBuilder.h"
#include "Misc/CString.h"
#include "Misc/Char.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace UE::GraphDsl
{
	namespace
	{
		bool IsDelimiterChar(TCHAR Ch)
		{
			return FChar::IsWhitespace(Ch)
				|| Ch == TEXT('(') || Ch == TEXT(')')
				|| Ch == TEXT('[') || Ch == TEXT(']')
				|| Ch == TEXT('"') || Ch == TEXT(';') || Ch == TEXT('`');
		}

		bool IsSafeBareAtom(const FString& Text)
		{
			if (Text.IsEmpty())
			{
				return false;
			}
			if (Text.Equals(TEXT("true"), ESearchCase::CaseSensitive)
				|| Text.Equals(TEXT("false"), ESearchCase::CaseSensitive))
			{
				return false;
			}
			// Must not start like a number or keyword
			const TCHAR First = Text[0];
			if (FChar::IsDigit(First) || First == TEXT(':')
				|| ((First == TEXT('-') || First == TEXT('+')) && Text.Len() > 1 && (FChar::IsDigit(Text[1]) || Text[1] == TEXT('.'))))
			{
				return false;
			}
			for (const TCHAR Ch : Text)
			{
				if (IsDelimiterChar(Ch) || Ch < 32 || Ch == 127)
				{
					return false;
				}
			}
			return true;
		}

		bool TryParseInt64Strict(const FString& Token, int64& OutVal)
		{
			if (Token.IsEmpty())
			{
				return false;
			}
			int32 Idx = 0;
			if (Token[Idx] == TEXT('-') || Token[Idx] == TEXT('+'))
			{
				++Idx;
			}
			if (Idx >= Token.Len())
			{
				return false;
			}
			for (; Idx < Token.Len(); ++Idx)
			{
				if (!FChar::IsDigit(Token[Idx]))
				{
					return false;
				}
			}
			TCHAR* EndPtr = nullptr;
			const int64 Parsed = FCString::Strtoi64(*Token, &EndPtr, 10);
			if (EndPtr == nullptr || *EndPtr != TEXT('\0'))
			{
				return false;
			}
			OutVal = Parsed;
			return true;
		}

		bool TryParseDoubleStrict(const FString& Token, double& OutVal)
		{
			if (Token.IsEmpty())
			{
				return false;
			}
			bool bHasDotOrExp = false;
			bool bHasDigit = false;
			int32 Idx = 0;
			if (Token[Idx] == TEXT('-') || Token[Idx] == TEXT('+'))
			{
				++Idx;
			}
			for (; Idx < Token.Len(); ++Idx)
			{
				const TCHAR Ch = Token[Idx];
				if (FChar::IsDigit(Ch))
				{
					bHasDigit = true;
				}
				else if (Ch == TEXT('.'))
				{
					bHasDotOrExp = true;
				}
				else if (Ch == TEXT('e') || Ch == TEXT('E'))
				{
					bHasDotOrExp = true;
					if (Idx + 1 < Token.Len() && (Token[Idx + 1] == TEXT('+') || Token[Idx + 1] == TEXT('-')))
					{
						++Idx;
					}
				}
				else
				{
					return false;
				}
			}
			if (!bHasDigit || !bHasDotOrExp)
			{
				return false;
			}
			auto Ansi = StringCast<ANSICHAR>(*Token);
			char* EndPtr = nullptr;
			const double Parsed = std::strtod(Ansi.Get(), &EndPtr);
			if (EndPtr == nullptr || *EndPtr != '\0' || !FMath::IsFinite(Parsed))
			{
				return false;
			}
			OutVal = Parsed;
			return true;
		}

		FString EnsureFloatDecimalPoint(FString Text)
		{
			if (!Text.Contains(TEXT(".")) && !Text.Contains(TEXT("e")) && !Text.Contains(TEXT("E")))
			{
				Text += TEXT(".0");
			}
			if (Text.Equals(TEXT("-0.0"), ESearchCase::CaseSensitive))
			{
				return TEXT("0.0");
			}
			return Text;
		}

		FString TrimFixedFloatZeros(FString Text)
		{
			if (Text.Contains(TEXT(".")))
			{
				while (Text.Len() > 1 && Text.EndsWith(TEXT("0")) && !Text.EndsWith(TEXT(".0")))
				{
					Text.LeftChopInline(1);
				}
			}
			return EnsureFloatDecimalPoint(MoveTemp(Text));
		}

		FString FormatCanonicalDouble(double Value)
		{
			if (!FMath::IsFinite(Value) || Value == 0.0)
			{
				return TEXT("0.0");
			}

			const double AbsVal = FMath::Abs(Value);
			char Buf[64];

			// Exact integer-valued floats in normal range: always render as e.g. "10.0", "-350.0", "220.0".
			const double Rounded = FMath::RoundToDouble(Value);
			if (Value == Rounded && AbsVal < 1e12)
			{
				std::snprintf(Buf, sizeof(Buf), "%.1f", Value);
				return EnsureFloatDecimalPoint(FString(ANSI_TO_TCHAR(Buf)));
			}

			const float AsFloat = static_cast<float>(Value);
			const bool bIsExactFloat32 = (static_cast<double>(AsFloat) == Value);

			// Normal human-readable range: prefer fixed-point decimal (never "1e+01" or "2.2e+02").
			if (AbsVal >= 1e-4 && AbsVal < 1e7)
			{
				if (bIsExactFloat32)
				{
					for (int32 Dec = 1; Dec <= 7; ++Dec)
					{
						std::snprintf(Buf, sizeof(Buf), "%.*f", Dec, static_cast<double>(AsFloat));
						const FString Cand = TrimFixedFloatZeros(FString(ANSI_TO_TCHAR(Buf)));
						if (FCString::Atof(*Cand) == AsFloat)
						{
							return Cand;
						}
					}
				}
				for (int32 Dec = 1; Dec <= 12; ++Dec)
				{
					std::snprintf(Buf, sizeof(Buf), "%.*f", Dec, Value);
					const FString Cand = TrimFixedFloatZeros(FString(ANSI_TO_TCHAR(Buf)));
					if (FCString::Atod(*Cand) == Value)
					{
						return Cand;
					}
				}
			}

			// Very tiny or huge numbers: shortest scientific notation.
			if (bIsExactFloat32)
			{
				for (int32 Prec = 1; Prec <= 9; ++Prec)
				{
					std::snprintf(Buf, sizeof(Buf), "%.*g", Prec, static_cast<double>(AsFloat));
					const FString Cand(ANSI_TO_TCHAR(Buf));
					if (FCString::Atof(*Cand) == AsFloat)
					{
						return EnsureFloatDecimalPoint(Cand);
					}
				}
			}

			for (int32 Prec = 1; Prec <= 17; ++Prec)
			{
				std::snprintf(Buf, sizeof(Buf), "%.*g", Prec, Value);
				const FString Cand(ANSI_TO_TCHAR(Buf));
				if (FCString::Atod(*Cand) == Value)
				{
					return EnsureFloatDecimalPoint(Cand);
				}
			}

			std::snprintf(Buf, sizeof(Buf), "%.17g", Value);
			return EnsureFloatDecimalPoint(FString(ANSI_TO_TCHAR(Buf)));
		}

		FString EscapeBacktickName(const FString& Raw)
		{
			FString Out;
			Out.Reserve(Raw.Len() + 2);
			Out.AppendChar(TEXT('`'));
			for (const TCHAR Ch : Raw)
			{
				if (Ch == TEXT('\\') || Ch == TEXT('`'))
				{
					Out.AppendChar(TEXT('\\'));
				}
				Out.AppendChar(Ch);
			}
			Out.AppendChar(TEXT('`'));
			return Out;
		}

		FString EscapeStringLiteral(const FString& Raw)
		{
			FString Out;
			Out.Reserve(Raw.Len() + 4);
			Out.AppendChar(TEXT('"'));
			for (const TCHAR Ch : Raw)
			{
				switch (Ch)
				{
				case TEXT('\\'): Out += TEXT("\\\\"); break;
				case TEXT('"'):  Out += TEXT("\\\""); break;
				case TEXT('\r'): Out += TEXT("\\r"); break;
				case TEXT('\t'): Out += TEXT("\\t"); break;
				default:
					// Preserve real newlines inside multi-line strings (e.g. CustomHlsl) identically to UE 5.9.
					Out.AppendChar(Ch);
					break;
				}
			}
			Out.AppendChar(TEXT('"'));
			return Out;
		}

		FString FormatSymbolAtom(const FDslForm& Form)
		{
			if (!Form.bExternalName)
			{
				if (Form.StringValue.StartsWith(TEXT(":")))
				{
					const FString Rest = Form.StringValue.Mid(1);
					if (Rest.StartsWith(TEXT("!")))
					{
						return Form.StringValue;
					}
					if (!Rest.IsEmpty() && IsSafeBareAtom(Rest))
					{
						return Form.StringValue;
					}
					return TEXT(":") + EscapeBacktickName(Rest);
				}
				if (Form.StringValue.IsEmpty())
				{
					return TEXT("``");
				}
				bool bNeedsBacktick = false;
				for (const TCHAR Ch : Form.StringValue)
				{
					if (IsDelimiterChar(Ch) || Ch < 32 || Ch == 127)
					{
						bNeedsBacktick = true;
						break;
					}
				}
				return bNeedsBacktick ? EscapeBacktickName(Form.StringValue) : Form.StringValue;
			}

			// External name: keep leading ':' or ':!' outside backticks.
			if (Form.StringValue.StartsWith(TEXT(":!")))
			{
				return TEXT(":!") + EscapeBacktickName(Form.StringValue.Mid(2));
			}
			if (Form.StringValue.StartsWith(TEXT(":")))
			{
				return TEXT(":") + EscapeBacktickName(Form.StringValue.Mid(1));
			}
			return EscapeBacktickName(Form.StringValue);
		}

		FString FormatCommentLine(const FString& RawLine)
		{
			if (RawLine.IsEmpty())
			{
				return TEXT(";");
			}
			if (RawLine[0] == TEXT(';') || RawLine[0] == TEXT('['))
			{
				return TEXT(";") + RawLine;
			}
			return TEXT("; ") + RawLine;
		}

		bool ContainsListItem(const FDslForm& Form)
		{
			for (const FDslForm& Item : Form.Items)
			{
				if (Item.Kind == EDslFormKind::List || !Item.LeadingCommentLines.IsEmpty() || !Item.TrailingComment.IsEmpty())
				{
					return true;
				}
			}
			return false;
		}

		bool ShouldDisplayAsBlock(const FDslForm& Form, const TSet<FString>& BlockHeads)
		{
			if (Form.Kind != EDslFormKind::List || Form.Items.IsEmpty())
			{
				return false;
			}
			const FString Head = Form.Head();
			if (Head.IsEmpty())
			{
				return false;
			}
			if (BlockHeads.Contains(Head))
			{
				return ContainsListItem(Form);
			}
			for (const FDslForm& Item : Form.Items)
			{
				if (!Item.LeadingCommentLines.IsEmpty() || !Item.TrailingComment.IsEmpty())
				{
					return true;
				}
			}
			return false;
		}

		void AppendIndent(FStringBuilderBase& Out, int32 Depth, int32 IndentSpaces)
		{
			for (int32 i = 0; i < Depth * IndentSpaces; ++i)
			{
				Out.AppendChar(TEXT(' '));
			}
		}

		void FormatFormInlineImpl(const FDslForm& Form, FStringBuilderBase& Out)
		{
			switch (Form.Kind)
			{
			case EDslFormKind::Symbol:
				Out.Append(FormatSymbolAtom(Form));
				break;
			case EDslFormKind::String:
				Out.Append(EscapeStringLiteral(Form.StringValue));
				break;
			case EDslFormKind::Int:
				Out.Append(FString::Printf(TEXT("%lld"), static_cast<long long>(Form.IntValue)));
				break;
			case EDslFormKind::Float:
				Out.Append(FormatCanonicalDouble(Form.FloatValue));
				break;
			case EDslFormKind::Bool:
				Out.Append(Form.bBoolValue ? TEXT("true") : TEXT("false"));
				break;
			case EDslFormKind::List:
				Out.AppendChar(TEXT('('));
				for (int32 i = 0; i < Form.Items.Num(); ++i)
				{
					if (i > 0)
					{
						Out.AppendChar(TEXT(' '));
					}
					FormatFormInlineImpl(Form.Items[i], Out);
				}
				Out.AppendChar(TEXT(')'));
				break;
			case EDslFormKind::Array:
				Out.AppendChar(TEXT('['));
				for (int32 i = 0; i < Form.Items.Num(); ++i)
				{
					if (i > 0)
					{
						Out.AppendChar(TEXT(' '));
					}
					FormatFormInlineImpl(Form.Items[i], Out);
				}
				Out.AppendChar(TEXT(']'));
				break;
			}
		}

		void FormatFormImpl(
			const FDslForm& Form,
			int32 Depth,
			int32 IndentSpaces,
			const TSet<FString>& BlockHeads,
			FStringBuilderBase& Out)
		{
			for (const FString& Comment : Form.LeadingCommentLines)
			{
				AppendIndent(Out, Depth, IndentSpaces);
				Out.Append(FormatCommentLine(Comment));
				Out.AppendChar(TEXT('\n'));
			}

			AppendIndent(Out, Depth, IndentSpaces);

			if (!ShouldDisplayAsBlock(Form, BlockHeads))
			{
				FormatFormInlineImpl(Form, Out);
				if (!Form.TrailingComment.IsEmpty())
				{
					Out.AppendChar(TEXT(' '));
					Out.Append(FormatCommentLine(Form.TrailingComment));
				}
				return;
			}

			// Block list formatting: keep signature (head + non-list leading atoms + keyword/non-list-value pairs)
			// on the opening line, then place each remaining child item on its own indented line.
			Out.AppendChar(TEXT('('));
			FormatFormInlineImpl(Form.Items[0], Out);

			int32 FirstChildIdx = 1;
			while (FirstChildIdx < Form.Items.Num())
			{
				const FDslForm& Item = Form.Items[FirstChildIdx];
				if (!Item.LeadingCommentLines.IsEmpty() || !Item.TrailingComment.IsEmpty())
				{
					break;
				}
				if (Item.Kind == EDslFormKind::List)
				{
					break;
				}
				if (Item.IsKeyword())
				{
					if (FirstChildIdx + 1 < Form.Items.Num())
					{
						const FDslForm& Val = Form.Items[FirstChildIdx + 1];
						if (Val.Kind == EDslFormKind::List && ShouldDisplayAsBlock(Val, BlockHeads))
						{
							// Put keyword on opening line and block value on next indented line.
							Out.AppendChar(TEXT(' '));
							FormatFormInlineImpl(Item, Out);
							++FirstChildIdx;
							break;
						}
						if (!Val.LeadingCommentLines.IsEmpty() || !Val.TrailingComment.IsEmpty())
						{
							break;
						}
						Out.AppendChar(TEXT(' '));
						FormatFormInlineImpl(Item, Out);
						Out.AppendChar(TEXT(' '));
						FormatFormInlineImpl(Val, Out);
						FirstChildIdx += 2;
						continue;
					}
					Out.AppendChar(TEXT(' '));
					FormatFormInlineImpl(Item, Out);
					++FirstChildIdx;
					continue;
				}

				Out.AppendChar(TEXT(' '));
				FormatFormInlineImpl(Item, Out);
				++FirstChildIdx;
			}

			bool bLastItemHadTrailingComment = false;
			for (int32 i = FirstChildIdx; i < Form.Items.Num(); )
			{
				const FDslForm& Child = Form.Items[i];
				Out.AppendChar(TEXT('\n'));

				// Pair a keyword with its value on one line when the value is inline.
				if (Child.IsKeyword() && i + 1 < Form.Items.Num()
					&& Child.LeadingCommentLines.IsEmpty() && Child.TrailingComment.IsEmpty())
				{
					const FDslForm& Val = Form.Items[i + 1];
					if (Val.LeadingCommentLines.IsEmpty())
					{
						AppendIndent(Out, Depth + 1, IndentSpaces);
						FormatFormInlineImpl(Child, Out);
						if (!ShouldDisplayAsBlock(Val, BlockHeads))
						{
							Out.AppendChar(TEXT(' '));
							FormatFormInlineImpl(Val, Out);
							if (!Val.TrailingComment.IsEmpty())
							{
								Out.AppendChar(TEXT(' '));
								Out.Append(FormatCommentLine(Val.TrailingComment));
								bLastItemHadTrailingComment = true;
							}
							else
							{
								bLastItemHadTrailingComment = false;
							}
							i += 2;
							continue;
						}
						// Keyword followed by block list value
						Out.AppendChar(TEXT('\n'));
						FormatFormImpl(Val, Depth + 2, IndentSpaces, BlockHeads, Out);
						bLastItemHadTrailingComment = !Val.TrailingComment.IsEmpty();
						i += 2;
						continue;
					}
				}

				FormatFormImpl(Child, Depth + 1, IndentSpaces, BlockHeads, Out);
				bLastItemHadTrailingComment = !Child.TrailingComment.IsEmpty();
				++i;
			}

			if (bLastItemHadTrailingComment)
			{
				Out.AppendChar(TEXT('\n'));
				AppendIndent(Out, Depth, IndentSpaces);
			}
			Out.AppendChar(TEXT(')'));

			if (!Form.TrailingComment.IsEmpty())
			{
				Out.AppendChar(TEXT(' '));
				Out.Append(FormatCommentLine(Form.TrailingComment));
			}
		}

		// ---- Recursive-descent parser ----
		struct FParserState
		{
			FStringView Src;
			int32 Pos = 0;
			int32 Line = 1;
			int32 Col = 1;
			int32 Depth = 0;
			static constexpr int32 MaxDepth = 256;

			bool AtEnd() const { return Pos >= Src.Len(); }
			TCHAR Peek(int32 Offset = 0) const { return (Pos + Offset < Src.Len()) ? Src[Pos + Offset] : TEXT('\0'); }

			TCHAR Advance()
			{
				const TCHAR Ch = Src[Pos++];
				if (Ch == TEXT('\n'))
				{
					++Line;
					Col = 1;
				}
				else
				{
					++Col;
				}
				return Ch;
			}

			FString ReadCommentBody()
			{
				// Skip leading ';'
				Advance();
				// Strip a single optional leading space after ';'
				if (!AtEnd() && Peek() == TEXT(' '))
				{
					Advance();
				}
				FString Body;
				while (!AtEnd() && Peek() != TEXT('\n') && Peek() != TEXT('\r'))
				{
					Body.AppendChar(Advance());
				}
				return Body;
			}

			void SkipHorizontalSpaces()
			{
				while (!AtEnd() && (Peek() == TEXT(' ') || Peek() == TEXT('\t') || Peek() == TEXT('\r')))
				{
					Advance();
				}
			}

			void SkipWhitespaceAndComments(TArray<FString>& OutLeadingComments, int32& OutFirstCommentLine)
			{
				while (!AtEnd())
				{
					const TCHAR Ch = Peek();
					if (Ch == TEXT(' ') || Ch == TEXT('\t') || Ch == TEXT('\r') || Ch == TEXT('\n'))
					{
						Advance();
						continue;
					}
					if (Ch == TEXT(';'))
					{
						if (OutLeadingComments.IsEmpty())
						{
							OutFirstCommentLine = Line;
						}
						OutLeadingComments.Add(ReadCommentBody());
						continue;
					}
					break;
				}
			}

			void TryReadTrailingComment(FDslForm& Target)
			{
				const int32 SavePos = Pos;
				const int32 SaveLine = Line;
				const int32 SaveCol = Col;
				SkipHorizontalSpaces();
				if (!AtEnd() && Peek() == TEXT(';'))
				{
					Target.TrailingComment = ReadCommentBody();
					return;
				}
				Pos = SavePos;
				Line = SaveLine;
				Col = SaveCol;
			}

			bool ParseBacktickRun(FString& OutDecoded, FDslParseError& OutError)
			{
				const int32 StartLine = Line;
				const int32 StartCol = Col;
				Advance(); // consume opening '`'
				OutDecoded.Reset();
				while (!AtEnd())
				{
					const TCHAR Ch = Advance();
					if (Ch == TEXT('`'))
					{
						return true;
					}
					if (Ch == TEXT('\\'))
					{
						if (AtEnd())
						{
							OutError = { StartLine, StartCol, TEXT("`"), TEXT("unterminated escape in backtick name") };
							return false;
						}
						const TCHAR Esc = Advance();
						OutDecoded.AppendChar(Esc);
					}
					else if (Ch == TEXT('\n') || Ch == TEXT('\r'))
					{
						OutError = { StartLine, StartCol, TEXT("`"), TEXT("unterminated backtick name before newline") };
						return false;
					}
					else
					{
						OutDecoded.AppendChar(Ch);
					}
				}
				OutError = { StartLine, StartCol, TEXT("`"), TEXT("unterminated backtick name") };
				return false;
			}

			bool ParseStringLiteral(FDslForm& OutForm, FDslParseError& OutError)
			{
				const int32 StartLine = Line;
				const int32 StartCol = Col;
				Advance(); // consume opening '"'
				FString Value;
				while (!AtEnd())
				{
					const TCHAR Ch = Advance();
					if (Ch == TEXT('"'))
					{
						OutForm = FDslForm::MakeString(MoveTemp(Value));
						OutForm.Line = StartLine;
						OutForm.Column = StartCol;
						return true;
					}
					if (Ch == TEXT('\\'))
					{
						if (AtEnd())
						{
							OutError = { StartLine, StartCol, TEXT("\""), TEXT("unterminated escape in string literal") };
							return false;
						}
						const TCHAR Esc = Advance();
						switch (Esc)
						{
						case TEXT('n'):  Value.AppendChar(TEXT('\n')); break;
						case TEXT('r'):  Value.AppendChar(TEXT('\r')); break;
						case TEXT('t'):  Value.AppendChar(TEXT('\t')); break;
						case TEXT('\\'): Value.AppendChar(TEXT('\\')); break;
						case TEXT('"'):  Value.AppendChar(TEXT('"')); break;
						default:         Value.AppendChar(Esc); break;
						}
					}
					else if (Ch == TEXT('\r'))
					{
						// Normalize CRLF -> LF inside multi-line string literals.
						if (!AtEnd() && Peek() == TEXT('\n'))
						{
							Advance();
						}
						Value.AppendChar(TEXT('\n'));
					}
					else
					{
						Value.AppendChar(Ch);
					}
				}
				OutError = { StartLine, StartCol, TEXT("\""), TEXT("unterminated string literal") };
				return false;
			}

			bool ParseForm(FDslForm& OutForm, TArray<FDslDanglingComment>* OutDangling, FDslParseError& OutError)
			{
				if (Depth > MaxDepth)
				{
					OutError = { Line, Col, TEXT("("), TEXT("maximum nesting depth exceeded") };
					return false;
				}

				const int32 StartLine = Line;
				const int32 StartCol = Col;
				const TCHAR Ch = Peek();

				if (Ch == TEXT('(') || Ch == TEXT('['))
				{
					const bool bIsArray = (Ch == TEXT('['));
					const TCHAR CloseChar = bIsArray ? TEXT(']') : TEXT(')');
					Advance();
					++Depth;

					TArray<FDslForm> Items;
					while (true)
					{
						TArray<FString> ChildLeading;
						int32 ChildCommentLine = 0;
						SkipWhitespaceAndComments(ChildLeading, ChildCommentLine);

						if (AtEnd())
						{
							OutError = { StartLine, StartCol, bIsArray ? TEXT("[") : TEXT("("),
								bIsArray ? TEXT("unterminated array '['") : TEXT("unterminated list '('") };
							return false;
						}
						if (Peek() == CloseChar)
						{
							if (!ChildLeading.IsEmpty() && OutDangling)
							{
								OutDangling->Add({ ChildCommentLine, MoveTemp(ChildLeading) });
							}
							Advance();
							break;
						}
						if (Peek() == (bIsArray ? TEXT(')') : TEXT(']')))
						{
							OutError = { Line, Col, FString::Chr(Peek()), TEXT("mismatched closing delimiter") };
							return false;
						}

						FDslForm Child;
						if (!ParseForm(Child, OutDangling, OutError))
						{
							return false;
						}
						Child.LeadingCommentLines = MoveTemp(ChildLeading);
						TryReadTrailingComment(Child);
						Items.Add(MoveTemp(Child));
					}

					--Depth;
					OutForm = bIsArray ? FDslForm::MakeArray(MoveTemp(Items)) : FDslForm::MakeList(MoveTemp(Items));
					OutForm.Line = StartLine;
					OutForm.Column = StartCol;
					return true;
				}

				if (Ch == TEXT(')') || Ch == TEXT(']'))
				{
					OutError = { StartLine, StartCol, FString::Chr(Ch), TEXT("unexpected closing delimiter") };
					return false;
				}

				if (Ch == TEXT('"'))
				{
					return ParseStringLiteral(OutForm, OutError);
				}

				if (Ch == TEXT('`'))
				{
					FString Name;
					if (!ParseBacktickRun(Name, OutError))
					{
						return false;
					}
					OutForm = FDslForm::MakeExternalName(MoveTemp(Name));
					OutForm.Line = StartLine;
					OutForm.Column = StartCol;
					return true;
				}

				// Keyword with backtick body: :`Name` or :!`Name`
				if (Ch == TEXT(':'))
				{
					if (Peek(1) == TEXT('`'))
					{
						Advance(); // ':'
						FString Name;
						if (!ParseBacktickRun(Name, OutError))
						{
							return false;
						}
						OutForm = FDslForm::MakeExternalName(TEXT(":") + Name);
						OutForm.Line = StartLine;
						OutForm.Column = StartCol;
						return true;
					}
					if (Peek(1) == TEXT('!') && Peek(2) == TEXT('`'))
					{
						Advance(); // ':'
						Advance(); // '!'
						FString Name;
						if (!ParseBacktickRun(Name, OutError))
						{
							return false;
						}
						OutForm = FDslForm::MakeExternalName(TEXT(":!") + Name);
						OutForm.Line = StartLine;
						OutForm.Column = StartCol;
						return true;
					}
				}

				// Bare atom (symbol, keyword, bool, int, float). Allow balanced '('...')' inside a bare token (e.g. Equal(==)).
				FString Token;
				int32 InlineParenDepth = 0;
				while (!AtEnd())
				{
					const TCHAR C = Peek();
					if (C == TEXT('(') && !Token.IsEmpty())
					{
						++InlineParenDepth;
						Token.AppendChar(Advance());
						continue;
					}
					if (C == TEXT(')') && InlineParenDepth > 0)
					{
						--InlineParenDepth;
						Token.AppendChar(Advance());
						continue;
					}
					if (InlineParenDepth == 0 && IsDelimiterChar(C))
					{
						break;
					}
					Token.AppendChar(Advance());
				}

				if (Token.IsEmpty())
				{
					OutError = { StartLine, StartCol, TEXT(""), TEXT("unexpected character") };
					return false;
				}

				if (Token.Equals(TEXT("true"), ESearchCase::CaseSensitive))
				{
					OutForm = FDslForm::MakeBool(true);
				}
				else if (Token.Equals(TEXT("false"), ESearchCase::CaseSensitive))
				{
					OutForm = FDslForm::MakeBool(false);
				}
				else
				{
					int64 IntVal = 0;
					double DoubleVal = 0.0;
					if (TryParseInt64Strict(Token, IntVal))
					{
						OutForm = FDslForm::MakeInt(IntVal);
					}
					else if (TryParseDoubleStrict(Token, DoubleVal))
					{
						OutForm = FDslForm::MakeFloat(DoubleVal);
					}
					else
					{
						OutForm = FDslForm::MakeSymbol(MoveTemp(Token));
					}
				}
				OutForm.Line = StartLine;
				OutForm.Column = StartCol;
				return true;
			}
		};
	} // anonymous namespace

	// ---- FDslForm ----

	FString FDslForm::Head() const
	{
		if (Kind == EDslFormKind::List && !Items.IsEmpty() && Items[0].Kind == EDslFormKind::Symbol)
		{
			return Items[0].StringValue;
		}
		return FString();
	}

	bool FDslForm::IsKeyword() const
	{
		return Kind == EDslFormKind::Symbol && StringValue.StartsWith(TEXT(":"));
	}

	bool FDslForm::IsMetaKeyword() const
	{
		return Kind == EDslFormKind::Symbol && StringValue.StartsWith(TEXT(":!"));
	}

	FString FDslForm::KeywordBody() const
	{
		return IsKeyword() ? StringValue.Mid(1) : FString();
	}

	FString FDslForm::MetaName() const
	{
		return IsMetaKeyword() ? StringValue.Mid(2) : FString();
	}

	const FDslForm* FDslForm::FindKeywordValue(FStringView Key) const
	{
		if (Kind != EDslFormKind::List)
		{
			return nullptr;
		}
		FStringView CleanKey = Key;
		if (!CleanKey.IsEmpty() && CleanKey[0] == TEXT(':'))
		{
			CleanKey.RightChopInline(1);
		}
		for (int32 i = 0; i + 1 < Items.Num(); ++i)
		{
			if (Items[i].IsKeyword())
			{
				const FString Body = Items[i].KeywordBody();
				if (FStringView(Body).Equals(CleanKey, ESearchCase::IgnoreCase))
				{
					return &Items[i + 1];
				}
			}
		}
		return nullptr;
	}

	bool FDslForm::Equals(const FDslForm& Other, bool bIgnoreMetaKeywords) const
	{
		if (Kind != Other.Kind)
		{
			return false;
		}
		switch (Kind)
		{
		case EDslFormKind::Symbol:
			return bExternalName == Other.bExternalName
				&& StringValue.Equals(Other.StringValue, ESearchCase::CaseSensitive);
		case EDslFormKind::String:
			return StringValue.Equals(Other.StringValue, ESearchCase::CaseSensitive);
		case EDslFormKind::Int:
			return IntValue == Other.IntValue;
		case EDslFormKind::Float:
			return (FMath::IsNaN(FloatValue) && FMath::IsNaN(Other.FloatValue)) || FloatValue == Other.FloatValue;
		case EDslFormKind::Bool:
			return bBoolValue == Other.bBoolValue;
		case EDslFormKind::Array:
		{
			if (Items.Num() != Other.Items.Num())
			{
				return false;
			}
			for (int32 i = 0; i < Items.Num(); ++i)
			{
				if (!Items[i].Equals(Other.Items[i], bIgnoreMetaKeywords))
				{
					return false;
				}
			}
			return true;
		}
		case EDslFormKind::List:
		{
			if (!bIgnoreMetaKeywords)
			{
				if (Items.Num() != Other.Items.Num())
				{
					return false;
				}
				for (int32 i = 0; i < Items.Num(); ++i)
				{
					if (!Items[i].Equals(Other.Items[i], false))
					{
						return false;
					}
				}
				return true;
			}
			TArray<const FDslForm*> A, B;
			auto Collect = [](const TArray<FDslForm>& Src, TArray<const FDslForm*>& Dst)
			{
				for (int32 i = 0; i < Src.Num(); ++i)
				{
					if (Src[i].IsMetaKeyword())
					{
						if (i + 1 < Src.Num() && !Src[i + 1].IsMetaKeyword())
						{
							++i;
						}
						continue;
					}
					Dst.Add(&Src[i]);
				}
			};
			Collect(Items, A);
			Collect(Other.Items, B);
			if (A.Num() != B.Num())
			{
				return false;
			}
			for (int32 i = 0; i < A.Num(); ++i)
			{
				if (!A[i]->Equals(*B[i], true))
				{
					return false;
				}
			}
			return true;
		}
		}
		return false;
	}

	FDslForm FDslForm::MakeSymbol(const FString& Name)
	{
		FDslForm F;
		F.Kind = EDslFormKind::Symbol;
		F.StringValue = Name;
		return F;
	}

	FDslForm FDslForm::MakeExternalName(const FString& Name)
	{
		FDslForm F;
		F.Kind = EDslFormKind::Symbol;
		F.StringValue = Name;
		F.bExternalName = true;
		return F;
	}

	FDslForm FDslForm::MakeString(const FString& Value)
	{
		FDslForm F;
		F.Kind = EDslFormKind::String;
		F.StringValue = Value;
		return F;
	}

	FDslForm FDslForm::MakeInt(int64 Value)
	{
		FDslForm F;
		F.Kind = EDslFormKind::Int;
		F.IntValue = Value;
		return F;
	}

	FDslForm FDslForm::MakeFloat(double Value)
	{
		FDslForm F;
		F.Kind = EDslFormKind::Float;
		F.FloatValue = Value;
		return F;
	}

	FDslForm FDslForm::MakeBool(bool bValue)
	{
		FDslForm F;
		F.Kind = EDslFormKind::Bool;
		F.bBoolValue = bValue;
		return F;
	}

	FDslForm FDslForm::MakeList(TArray<FDslForm> InItems)
	{
		FDslForm F;
		F.Kind = EDslFormKind::List;
		F.Items = MoveTemp(InItems);
		return F;
	}

	FDslForm FDslForm::MakeArray(TArray<FDslForm> InItems)
	{
		FDslForm F;
		F.Kind = EDslFormKind::Array;
		F.Items = MoveTemp(InItems);
		return F;
	}

	void RemoveMetaKeywordPairs(TArray<FDslForm>& Forms, FStringView MetaKey)
	{
		for (FDslForm& Form : Forms)
		{
			if (Form.Kind == EDslFormKind::List)
			{
				TArray<FDslForm> Filtered;
				Filtered.Reserve(Form.Items.Num());
				for (int32 i = 0; i < Form.Items.Num(); ++i)
				{
					if (Form.Items[i].IsMetaKeyword())
					{
						const FString MName = Form.Items[i].MetaName();
						if (FStringView(MName).Equals(MetaKey, ESearchCase::IgnoreCase))
						{
							if (i + 1 < Form.Items.Num() && !Form.Items[i + 1].IsKeyword())
							{
								++i;
							}
							continue;
						}
					}
					Filtered.Add(MoveTemp(Form.Items[i]));
				}
				Form.Items = MoveTemp(Filtered);
				RemoveMetaKeywordPairs(Form.Items, MetaKey);
			}
			else if (Form.Kind == EDslFormKind::Array)
			{
				RemoveMetaKeywordPairs(Form.Items, MetaKey);
			}
		}
	}

	FString DescribeForm(const FDslForm& Form)
	{
		FString Rendered = FormatDslFormInline(Form);
		if (Rendered.Len() > 80)
		{
			Rendered = Rendered.Left(77) + TEXT("...");
		}
		return Rendered;
	}

	// ---- Formatter ----

	FString FormatDslFormInline(const FDslForm& Form)
	{
		TStringBuilder<256> Out;
		FormatFormInlineImpl(Form, Out);
		return FString(Out);
	}

	FString FormatDslDocument(const TArray<FDslForm>& Forms, const FDslFormatOptions& Options)
	{
		TSet<FString> BlockHeads;
		for (const FString& Head : Options.DisplayBlockHeads)
		{
			BlockHeads.Add(Head);
		}
		TStringBuilder<2048> Out;
		for (int32 i = 0; i < Forms.Num(); ++i)
		{
			if (i > 0)
			{
				Out.Append(TEXT("\n\n"));
			}
			FormatFormImpl(Forms[i], 0, Options.IndentSpaces, BlockHeads, Out);
		}
		return FString(Out);
	}

	// ---- Parser ----

	TValueOrError<TArray<FDslForm>, FDslParseError> FDslParser::Parse(
		FStringView Source,
		TArray<FDslDanglingComment>* OutDanglingComments)
	{
		if (OutDanglingComments)
		{
			OutDanglingComments->Reset();
		}
		FParserState State;
		State.Src = Source;

		// Skip UTF-8 BOM if present.
		if (!State.AtEnd() && State.Peek() == 0xFEFF)
		{
			State.Advance();
		}

		TArray<FDslForm> Forms;
		while (true)
		{
			TArray<FString> Leading;
			int32 CommentLine = 0;
			State.SkipWhitespaceAndComments(Leading, CommentLine);
			if (State.AtEnd())
			{
				if (!Leading.IsEmpty() && OutDanglingComments)
				{
					OutDanglingComments->Add({ CommentLine, MoveTemp(Leading) });
				}
				break;
			}

			FDslForm Form;
			FDslParseError Err;
			if (!State.ParseForm(Form, OutDanglingComments, Err))
			{
				return MakeError(MoveTemp(Err));
			}
			Form.LeadingCommentLines = MoveTemp(Leading);
			State.TryReadTrailingComment(Form);
			Forms.Add(MoveTemp(Form));
		}
		return MakeValue(MoveTemp(Forms));
	}

	// ---- Names ----

	namespace Names
	{
		FString EncodeSegment(const FString& Name)
		{
			return IsSafeBareAtom(Name) ? Name : EscapeBacktickName(Name);
		}

		FString EncodeScopeSegment(const FString& Name)
		{
			if (Name.Contains(TEXT("/")) || !IsSafeBareAtom(Name))
			{
				return EscapeBacktickName(Name);
			}
			return Name;
		}

		FString DecodeSegment(const FString& Segment)
		{
			if (Segment.Len() >= 2 && Segment[0] == TEXT('`') && Segment[Segment.Len() - 1] == TEXT('`'))
			{
				FString Out;
				Out.Reserve(Segment.Len() - 2);
				for (int32 i = 1; i + 1 < Segment.Len(); ++i)
				{
					if (Segment[i] == TEXT('\\') && i + 2 < Segment.Len())
					{
						++i;
					}
					Out.AppendChar(Segment[i]);
				}
				return Out;
			}
			return Segment;
		}

		TArray<FString> SplitScopeSegments(const FString& Scope)
		{
			TArray<FString> Result;
			if (Scope.IsEmpty())
			{
				return Result;
			}
			FString Current;
			bool bInBackticks = false;
			for (int32 i = 0; i < Scope.Len(); ++i)
			{
				const TCHAR Ch = Scope[i];
				if (bInBackticks)
				{
					Current.AppendChar(Ch);
					if (Ch == TEXT('\\') && i + 1 < Scope.Len())
					{
						Current.AppendChar(Scope[++i]);
					}
					else if (Ch == TEXT('`'))
					{
						bInBackticks = false;
					}
				}
				else
				{
					if (Ch == TEXT('`'))
					{
						bInBackticks = true;
						Current.AppendChar(Ch);
					}
					else if (Ch == TEXT('/'))
					{
						Result.Add(DecodeSegment(Current));
						Current.Reset();
					}
					else
					{
						Current.AppendChar(Ch);
					}
				}
			}
			Result.Add(DecodeSegment(Current));
			return Result;
		}

		FString CanonicalScope(const FString& Scope)
		{
			const TArray<FString> Segments = SplitScopeSegments(Scope);
			if (Segments.IsEmpty())
			{
				return FString();
			}
			TArray<FString> Encoded;
			Encoded.Reserve(Segments.Num());
			for (const FString& Seg : Segments)
			{
				Encoded.Add(EncodeScopeSegment(Seg));
			}
			return FString::Join(Encoded, TEXT("/"));
		}

		FString UniquifyName(const FString& Base, TFunctionRef<bool(const FString&)> IsTaken, bool bClampToNameSize)
		{
			auto Clamp = [bClampToNameSize](const FString& S, int32 ReserveSuffix) -> FString
			{
				if (!bClampToNameSize)
				{
					return S;
				}
				const int32 MaxLen = FMath::Max(1, NAME_SIZE - 1 - ReserveSuffix);
				return S.Len() > MaxLen ? S.Left(MaxLen) : S;
			};

			FString Candidate = Clamp(Base, 0);
			if (!IsTaken(Candidate))
			{
				return Candidate;
			}
			for (int32 Suffix = 2; Suffix < 100000; ++Suffix)
			{
				const FString SuffixStr = FString::Printf(TEXT("_%d"), Suffix);
				Candidate = Clamp(Base, SuffixStr.Len()) + SuffixStr;
				if (!IsTaken(Candidate))
				{
					return Candidate;
				}
			}
			return Base;
		}

		FName FindExistingName(const FString& Name)
		{
			if (Name.IsEmpty() || Name.Len() >= NAME_SIZE)
			{
				return NAME_None;
			}
			const FName Found(*Name, FNAME_Find);
			if (Found.IsNone())
			{
				return NAME_None;
			}
			return Found.ToString().Equals(Name, ESearchCase::IgnoreCase) ? Found : NAME_None;
		}
	} // namespace Names

	// ---- Values ----

	namespace Values
	{
		FDslForm BareOrString(const FString& Text)
		{
			return IsSafeBareAtom(Text) ? FDslForm::MakeSymbol(Text) : FDslForm::MakeString(Text);
		}

		FDslForm LocalName(const FString& Name)
		{
			return IsSafeBareAtom(Name) ? FDslForm::MakeSymbol(Name) : FDslForm::MakeExternalName(Name);
		}

		bool StripRefPrefix(const FString& Text, FString& OutPath)
		{
			for (const TCHAR* Prefix : { ObjPrefix, ClassPrefix, SoftPrefix })
			{
				if (Text.StartsWith(Prefix, ESearchCase::CaseSensitive))
				{
					OutPath = Text.Mid(FCString::Strlen(Prefix));
					return true;
				}
			}
			return false;
		}

		bool IsTupleForm(const FDslForm& Form)
		{
			if (Form.Kind != EDslFormKind::List || Form.Items.Num() < 2)
			{
				return false;
			}
			for (const FDslForm& Item : Form.Items)
			{
				if (!IsNumberForm(Item))
				{
					return false;
				}
			}
			return true;
		}

		bool IsStructForm(const FDslForm& Form)
		{
			return Form.Kind == EDslFormKind::List && !Form.Items.IsEmpty()
				&& IsSymbolNamed(Form.Items[0], TEXT("struct"));
		}

		bool ParseKeywordPairs(const FDslForm& Form, int32 First, TArray<TPair<FString, const FDslForm*>>& OutPairs)
		{
			OutPairs.Reset();
			if (Form.Kind != EDslFormKind::List || First < 0 || First > Form.Items.Num())
			{
				return false;
			}
			for (int32 i = First; i < Form.Items.Num(); )
			{
				if (!Form.Items[i].IsKeyword())
				{
					return false;
				}
				if (i + 1 >= Form.Items.Num())
				{
					return false;
				}
				OutPairs.Emplace(Form.Items[i].KeywordBody(), &Form.Items[i + 1]);
				i += 2;
			}
			return true;
		}

		bool ParseStructPairs(const FDslForm& Form, TArray<TPair<FString, const FDslForm*>>& OutPairs)
		{
			OutPairs.Reset();
			if (!IsStructForm(Form))
			{
				return false;
			}
			int32 First = 1;
			// Optional informational struct type tag after 'struct' if non-keyword symbol/string.
			if (First < Form.Items.Num() && !Form.Items[First].IsKeyword()
				&& (Form.Items[First].Kind == EDslFormKind::Symbol || Form.Items[First].Kind == EDslFormKind::String))
			{
				++First;
			}
			return ParseKeywordPairs(Form, First, OutPairs);
		}
	} // namespace Values

	// ---- TextEdits ----

	TValueOrError<FString, FDslTextEditError> ApplyTextEdits(
		const FString& BaseText,
		const TArray<FDslTextEdit>& Edits)
	{
		FString Working = BaseText;
		for (int32 Idx = 0; Idx < Edits.Num(); ++Idx)
		{
			const FDslTextEdit& Edit = Edits[Idx];
			if (Edit.OldString.IsEmpty())
			{
				return MakeError(FDslTextEditError{ Idx, ErrorCodes::EditEmptyOld, TEXT("OldString must not be empty.") });
			}
			if (Edit.OldString.Equals(Edit.NewString, ESearchCase::CaseSensitive))
			{
				continue;
			}

			const int32 FirstPos = Working.Find(Edit.OldString, ESearchCase::CaseSensitive, ESearchDir::FromStart, 0);
			if (FirstPos == INDEX_NONE)
			{
				return MakeError(FDslTextEditError{
					Idx,
					ErrorCodes::EditNotFound,
					FString::Printf(TEXT("edit[%d]: OldString not found in current DSL text."), Idx) });
			}

			if (!Edit.bReplaceAll)
			{
				const int32 SecondPos = Working.Find(Edit.OldString, ESearchCase::CaseSensitive, ESearchDir::FromStart, FirstPos + Edit.OldString.Len());
				if (SecondPos != INDEX_NONE)
				{
					return MakeError(FDslTextEditError{
						Idx,
						ErrorCodes::EditNotUnique,
						FString::Printf(TEXT("edit[%d]: OldString matched multiple times; include more surrounding context or set bReplaceAll=true."), Idx) });
				}
				Working = Working.Left(FirstPos) + Edit.NewString + Working.Mid(FirstPos + Edit.OldString.Len());
			}
			else
			{
				Working.ReplaceInline(*Edit.OldString, *Edit.NewString, ESearchCase::CaseSensitive);
			}
		}
		return MakeValue(MoveTemp(Working));
	}

	// ---- Error & LowerKit ----

	FString FGraphDslError::FormatForModel() const
	{
		TStringBuilder<512> Out;
		for (int32 i = 0; i < Items.Num(); ++i)
		{
			const FGraphDslErrorItem& Item = Items[i];
			if (i > 0)
			{
				Out.AppendChar(TEXT('\n'));
			}
			if (!Item.ErrorCode.IsNone())
			{
				Out.Appendf(TEXT("[%s] "), *Item.ErrorCode.ToString());
			}
			if (!Item.Context.IsEmpty() && Item.Line > 0)
			{
				Out.Appendf(TEXT("[%s line %d] "), *Item.Context, Item.Line);
			}
			else if (!Item.Context.IsEmpty())
			{
				Out.Appendf(TEXT("[%s] "), *Item.Context);
			}
			else if (Item.Line > 0)
			{
				Out.Appendf(TEXT("[line %d] "), Item.Line);
			}
			Out.Append(Item.Message);
		}
		if (!SchemaText.IsEmpty())
		{
			Out.Append(TEXT("\n\nExpected schema:\n"));
			Out.Append(SchemaText);
		}
		return FString(Out);
	}

	FGraphDslError FGraphDslError::Make(
		FName ErrorCode,
		EGraphDslErrorKind Kind,
		const FString& Message,
		const FString& Context,
		int32 Line)
	{
		FGraphDslError Err;
		Err.Kind = Kind;
		Err.Items.Add(FGraphDslErrorItem{ ErrorCode, Message, Context, Line });
		return Err;
	}

	FString NameListText(const TArray<FString>& Items)
	{
		return TEXT("[") + FString::Join(Items, TEXT(", ")) + TEXT("]");
	}

	TArray<FString> SplitLines(const FString& Text)
	{
		TArray<FString> Lines;
		if (Text.IsEmpty())
		{
			return Lines;
		}
		int32 Start = 0;
		for (int32 i = 0; i < Text.Len(); ++i)
		{
			if (Text[i] == TEXT('\n'))
			{
				int32 End = i;
				if (End > Start && Text[End - 1] == TEXT('\r'))
				{
					--End;
				}
				Lines.Add(Text.Mid(Start, End - Start));
				Start = i + 1;
			}
		}
		int32 End = Text.Len();
		if (End > Start && Text[End - 1] == TEXT('\r'))
		{
			--End;
		}
		Lines.Add(Text.Mid(Start, End - Start));
		return Lines;
	}

	FString DanglingCommentWarning(const FDslDanglingComment& Dropped)
	{
		return FString::Printf(TEXT("Dropped %d trailing comment line(s) at line %d with no following form."), Dropped.Lines.Num(), Dropped.Line);
	}

	void FLowerDiagnostics::Fail(FName ErrorCode, EGraphDslErrorKind Kind, const FString& Message, const FString& Context, int32 Line)
	{
		if (Failed())
		{
			return;
		}
		Error = FGraphDslError::Make(ErrorCode, Kind, Message, Context, Line);
	}

	void FLowerDiagnostics::FailWithSchema(FName ErrorCode, EGraphDslErrorKind Kind, const FString& Message, const FString& SchemaText, int32 Line)
	{
		if (Failed())
		{
			return;
		}
		Error = FGraphDslError::Make(ErrorCode, Kind, Message, FString(), Line);
		Error.SchemaText = SchemaText;
	}

	void FLowerDiagnostics::AddItem(FName ErrorCode, const FString& Message, const FString& Context, int32 Line)
	{
		if (!Failed())
		{
			return;
		}
		Error.Items.Add(FGraphDslErrorItem{ ErrorCode, Message, Context, Line });
	}

	void FLowerDiagnostics::WrapForm(const FString& FormText, int32 Line)
	{
		if (!Error.Items.IsEmpty())
		{
			if (Error.Items[0].Context.IsEmpty())
			{
				Error.Items[0].Context = FormText;
			}
			if (Error.Items[0].Line == 0 && Line > 0)
			{
				Error.Items[0].Line = Line;
			}
		}
	}

	void FLowerDiagnostics::SetContextIfEmpty(const FString& Context)
	{
		for (FGraphDslErrorItem& Item : Error.Items)
		{
			if (Item.Context.IsEmpty())
			{
				Item.Context = Context;
			}
		}
	}

	namespace Forms
	{
		bool PartitionDocuments(
			const TArray<FDslForm>& Forms,
			const TArray<FString>& ContainerHeads,
			TFunctionRef<bool(const FString& Head, const FString& Name)> CanRepeat,
			TArray<FDslDocument>& OutDocuments,
			FGraphDslError& OutError)
		{
			OutDocuments.Reset();
			TSet<FString> SeenKeys;

			for (const FDslForm& Form : Forms)
			{
				if (Form.Kind != EDslFormKind::List || Form.Items.Num() < 2)
				{
					OutError = FGraphDslError::Make(
						ErrorCodes::UnknownHead,
						EGraphDslErrorKind::UnknownHead,
						FString::Printf(TEXT("Expected a top-level container form (%s <Name> ...), got %s."), *NameListText(ContainerHeads), *DescribeForm(Form)),
						FString(),
						Form.Line);
					return false;
				}
				const FString Head = Form.Head();
				FString MatchedHead;
				for (const FString& Allowed : ContainerHeads)
				{
					if (Head.Equals(Allowed, ESearchCase::IgnoreCase))
					{
						MatchedHead = Allowed;
						break;
					}
				}
				if (MatchedHead.IsEmpty())
				{
					OutError = FGraphDslError::Make(
						ErrorCodes::UnknownHead,
						EGraphDslErrorKind::UnknownHead,
						FString::Printf(TEXT("Unknown top-level head '%s'; expected one of %s."), *Head, *NameListText(ContainerHeads)),
						FString(),
						Form.Line);
					return false;
				}
				if (Form.Items[1].Kind != EDslFormKind::Symbol && Form.Items[1].Kind != EDslFormKind::String)
				{
					OutError = FGraphDslError::Make(
						ErrorCodes::BadArgs,
						EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Container '%s' requires a symbol or string name, got %s."), *MatchedHead, *DescribeForm(Form.Items[1])),
						FString(),
						Form.Line);
					return false;
				}
				const FString Name = Form.Items[1].StringValue;
				const FString DedupKey = MatchedHead.ToLower() + TEXT(":") + Name.ToLower();
				if (!CanRepeat(MatchedHead, Name) && SeenKeys.Contains(DedupKey))
				{
					OutError = FGraphDslError::Make(
						ErrorCodes::DuplicateDocument,
						EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Duplicate top-level (%s `%s`) document."), *MatchedHead, *Name),
						FString(),
						Form.Line);
					return false;
				}
				SeenKeys.Add(DedupKey);
				OutDocuments.Add(FDslDocument{ MatchedHead, Name, &Form });
			}
			return true;
		}

		bool PartitionDocuments(
			const TArray<FDslForm>& Forms,
			const TArray<FString>& ContainerHeads,
			TArray<FDslDocument>& OutDocuments,
			FGraphDslError& OutError)
		{
			return PartitionDocuments(
				Forms,
				ContainerHeads,
				[](const FString&, const FString&) { return false; },
				OutDocuments,
				OutError);
		}

		const FDslDocument* MatchScopedDocument(
			const TArray<FDslDocument>& Documents,
			const FString& Scope,
			const FString& EntryName,
			const FString& RequiredHead,
			FGraphDslError& OutError)
		{
			if (Documents.Num() != 1)
			{
				OutError = FGraphDslError::Make(
					ErrorCodes::ScopeMismatch,
					EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Scoped write to '%s' must contain exactly one (%s `%s`) document, found %d."), *Scope, *RequiredHead, *EntryName, Documents.Num()));
				return nullptr;
			}
			const FDslDocument& Doc = Documents[0];
			if (!Doc.Head.Equals(RequiredHead, ESearchCase::CaseSensitive) || !Names::EqualsNoCase(Doc.Name, EntryName))
			{
				OutError = FGraphDslError::Make(
					ErrorCodes::ScopeMismatch,
					EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Scoped write to '%s' expected (%s `%s`), got (%s `%s`)."), *Scope, *RequiredHead, *EntryName, *Doc.Head, *Doc.Name),
					FString(),
					Doc.Form ? Doc.Form->Line : 0);
				return nullptr;
			}
			return &Doc;
		}
	} // namespace Forms

	// ---- Docs & Vocabulary ----

	const FString& GetCommonGrammarDocs()
	{
		static const FString CommonDocs = TEXT(
			"# Graph DSL: common grammar\n\n"
			"Documents are sequences of S-expression forms:\n"
			"- Lists: `(head arg1 :`Key` value ...)`\n"
			"- Arrays: `[elem1 elem2 ...]`\n"
			"- Atoms: symbols, backtick-quoted external names (`` `Name` ``), strings (`\"...\"`), integers, floats (`1.0`), booleans (`true` / `false`), and keywords (`:`Key``).\n"
			"- Comments: `;` starts a line comment; own-line comments attach to the following form and trailing comments attach to the preceding form.\n"
			"- Revisions & Editing: `Read` returns canonical DSL plus an opaque `Revision` token; pass `Revision` to `Edit` for optimistic concurrency checking.\n"
			"- Upsert & Deletion: `Write` upserts named top-level containers; delete explicitly with `(head `Name` :!delete)`.\n");
		return CommonDocs;
	}

	FString DialectDocsFor(const IGraphDslDomain& Domain)
	{
		const FGraphDslDomainInfo& Info = Domain.GetInfo();
		return FString::Printf(TEXT("# Dialect: %s\n\n%s"), *Info.DomainName.ToString(), *Info.DialectDocs);
	}

	bool ValidateDomainVocabulary(const FGraphDslDomainInfo& Info, FString& OutError)
	{
		static const TSet<FString> ReservedHeads = {
			TEXT("bind"), TEXT("wire"), TEXT("if"), TEXT("elif"), TEXT("else"),
			TEXT("select"), TEXT("switch"), TEXT("for"), TEXT("while"), TEXT("break"),
			TEXT("return"), TEXT("goto"), TEXT("params"), TEXT("inputs"), TEXT("outputs"),
			TEXT("returns"), TEXT("locals")
		};

		if (Info.DomainName.IsNone())
		{
			OutError = TEXT("DomainName must not be empty.");
			return false;
		}

		TSet<FString> VocabSet;
		for (const FString& Word : Info.Vocabulary)
		{
			if (Word.IsEmpty())
			{
				OutError = TEXT("Vocabulary contains an empty entry.");
				return false;
			}
			if (ReservedHeads.Contains(Word))
			{
				OutError = FString::Printf(TEXT("Vocabulary word '%s' collides with a reserved GraphDsl head."), *Word);
				return false;
			}
			if (VocabSet.Contains(Word))
			{
				OutError = FString::Printf(TEXT("Duplicate vocabulary word '%s'."), *Word);
				return false;
			}
			VocabSet.Add(Word);
		}

		auto CheckDisjointAndValid = [&](const TArray<FString>& List, const TCHAR* ListName) -> bool
		{
			TSet<FString> Seen;
			for (const FString& Item : List)
			{
				if (Item.IsEmpty())
				{
					OutError = FString::Printf(TEXT("%s contains an empty entry."), ListName);
					return false;
				}
				if (Seen.Contains(Item))
				{
					OutError = FString::Printf(TEXT("%s contains duplicate '%s'."), ListName, *Item);
					return false;
				}
				Seen.Add(Item);
			}
			return true;
		};

		return CheckDisjointAndValid(Info.ContainerHeads, TEXT("ContainerHeads"))
			&& CheckDisjointAndValid(Info.StatementHeads, TEXT("StatementHeads"))
			&& CheckDisjointAndValid(Info.ValueFormHeads, TEXT("ValueFormHeads"))
			&& CheckDisjointAndValid(Info.DisplayBlockHeads, TEXT("DisplayBlockHeads"));
	}
}
