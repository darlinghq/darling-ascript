// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Syntax tree produced by the parser and walked by the runtime.

#ifndef AS_AST_H
#define AS_AST_H

#include "value.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace as {

enum class NK {
	// expressions
	Literal,     // lit
	ListLit,     // kids
	RecordLit,   // labels (key in keys[])
	Var,         // name
	Binary,      // op, kids[0..1]
	Unary,       // op, kids[0]
	And, Or,     // kids[0..1]
	Coerce,      // kids[0] as kids[1]
	Property,    // key / name (lower) on cont (null: implicit target)
	Element,     // code/name, form, kids[0..1] keys, cont
	Call,        // name, kids = positional arguments, cont = explicit target
	LabeledCall, // name, kids[0] = direct parameter (may be null), labels, cont
	Command,     // built-in command: name, kids[0] = direct parameter, labels
	Me, It, Result,
	My, Its,     // kids[0] evaluated against me / it
	RefTo,       // a reference to kids[0]
	Continue,    // kids[0] = Call or LabeledCall
	Filter,      // cont whose kids[0]
	FileSpec,    // name = "posix file" | "file" | "alias" | "date"; kids[0]; cont (date ... of d)
	// statements
	Block,
	ExprStmt,
	Set,         // kids[0] target, kids[1] value
	Copy,        // kids[0] value, kids[1] target
	Return,      // kids[0] optional
	If,          // kids: cond, block, [cond, block]..., [else block]
	RepeatForever, RepeatTimes, RepeatWhile, RepeatUntil, // kids[0] = count/cond (not forever), kids.back() body
	RepeatWith,  // name, kids: from, to, by(optional or null), body
	RepeatIn,    // name, kids: list, body
	Exit,
	Try,         // kids[0] body, kids[1] handler (optional); labels = error variables
	Error,       // labels: message, number, from, partial, to
	Tell,        // kids[0] target, kids[1] body
	Considering, // flagsOn / flagsOff, kids[0] body
	Global, Local, // names
	ScriptStmt,  // script (inside handlers: create and bind a script object)
	Nop,
};

struct Node;
typedef std::shared_ptr<Node> NodeP;
struct HandlerDef;
struct ScriptDef;
typedef std::shared_ptr<HandlerDef> HandlerDefP;
typedef std::shared_ptr<ScriptDef> ScriptDefP;

enum class ElemForm { Index, Range, Every, First, Last, Middle, Some, Id, RangeSpec, Before, After };

struct Node {
	NK k;
	size_t b = 0, e = 0;          // source byte range
	size_t specEnd = 0;           // Property/Element: end of the specifier before "of"
	std::vector<NodeP> kids;
	NodeP cont;                   // container or explicit target
	std::string name;             // identifier (canonical), lower-cased property/command name
	std::string op;
	Value lit;
	RecordKey key;
	FourCC code = 0;              // element or class code
	ElemForm form = ElemForm::Index;
	std::vector<std::pair<std::string, NodeP>> labels;
	std::vector<RecordKey> keys;
	std::vector<std::string> names;
	ScriptDefP script;
	unsigned flagsOn = 0, flagsOff = 0;
	bool folded = false;          // constant-folded at compile time
};

struct HandlerDef {
	std::string name;             // canonical spelling
	std::string lname;
	bool labeled = false;
	std::vector<NodeP> params;    // positional parameters (Var or pattern nodes)
	NodeP direct;                 // labeled: direct parameter
	std::vector<std::pair<std::string, NodeP>> labelParams; // labeled: preposition -> parameter
	std::vector<std::pair<std::string, NodeP>> givenParams; // labeled: user label -> parameter
	NodeP body;
	size_t b = 0, e = 0;
};

struct ScriptDef {
	std::string name;
	std::vector<std::pair<std::string, NodeP>> properties; // in declaration order
	std::vector<std::pair<std::string, ScriptDefP>> scripts;   // nested script definitions
	std::vector<std::string> order;    // property / script names in declaration order
	std::map<std::string, HandlerDefP> handlers; // by lower-case name
	NodeP runBody;                     // implicit run handler (top-level statements)
	// the definition that the script ends with, when no statement follows it
	enum class Last { Statement, Handler, Script, Property } lastKind = Last::Statement;
	std::string lastName;              // canonical spelling
	bool hasExplicitRun = false;
};

} // namespace as

#endif
