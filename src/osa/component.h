// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The AppleScript scripting component: the OSA calls of Apple's Open Scripting
// Architecture reference, implemented on the language core.  Each method has the
// meaning and the parameters of the OSA function of the same name, minus the
// component instance.  Inside Darling a Component Manager dispatcher calls them.

#ifndef AS_OSA_COMPONENT_H
#define AS_OSA_COMPONENT_H

#include "osa.h"
#include "../core/host.h"

#include <map>
#include <memory>
#include <optional>
#include <string>

namespace as {

class Interpreter;
struct Value;
struct ScriptObject;

namespace osa {

class AppleScriptComponent {
public:
	AppleScriptComponent(Host* host, LocaleSettings locale);
	~AppleScriptComponent();

	// compiling and running
	OSAError compile(const AEDesc* sourceData, SInt32 modeFlags, OSAID* previousAndResultingScriptID);
	OSAError execute(OSAID compiledScriptID, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID);
	OSAError compileExecute(const AEDesc* sourceData, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID);
	OSAError dispose(OSAID scriptID);

	// results and errors
	OSAError display(OSAID scriptValueID, DescType desiredType, SInt32 modeFlags, AEDesc* resultingText);
	OSAError scriptError(OSType selector, DescType desiredType, AEDesc* resultingErrorDescription);
	OSAError getSource(OSAID scriptID, DescType desiredType, AEDesc* resultingSourceData);

	// script values and descriptors
	OSAError coerceFromDesc(const AEDesc* scriptData, SInt32 modeFlags, OSAID* resultingScriptID);
	OSAError coerceToDesc(OSAID scriptID, DescType desiredType, SInt32 modeFlags, AEDesc* result);

	// stored scripts: compiled script data (.scpt) or source text
	OSAError load(const AEDesc* scriptData, SInt32 modeFlags, OSAID* resultingScriptID);

private:
	struct Entry;
	struct ErrorInfo;

	Host* host_;
	LocaleSettings locale_;
	std::map<OSAID, std::shared_ptr<Entry>> ids_;
	OSAID nextID_ = 1;
	std::unique_ptr<ErrorInfo> error_;

	OSAID add(std::shared_ptr<Entry> e);
	std::shared_ptr<Entry> find(OSAID id) const;
	OSAError compileText(const std::string& source, OSAID* idInOut);
	OSAError textDesc(const std::string& utf8, DescType desiredType, AEDesc* result);
};

} // namespace osa
} // namespace as

#endif
