// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The AppleScript runtime: script objects, handler calls, statement execution,
// operators and coercions.

#ifndef AS_RUNTIME_H
#define AS_RUNTIME_H

#include "ast.h"
#include "host.h"
#include "value.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace as {

// A run-time error as AppleScript reports it (number, message and the optional
// "from", "partial result" and "to" parts of the error command).
struct ScriptError {
	int number = -2700;
	std::optional<Value> message;
	std::optional<Value> from, partial, to;
	bool hasRange = false;
	bool noRange = false;
	size_t b = 0, e = 0;
	// Raised by the error command or by a message that nothing handles; OSAScriptError
	// names the application for these errors and for no others.
	bool fromApplication = false;

	std::string messageText() const;
};

struct ScriptObject {
	std::string name;
	ScriptDefP def;
	std::map<std::string, BoxP> props;          // lower-case name -> box
	std::vector<std::string> propOrder;
	std::map<std::string, HandlerDefP> handlers;
	Value parent;                                 // inherited object (default: AppleScript)
	std::shared_ptr<ScriptObject> lexical;        // enclosing script
	std::set<std::string> globals;                // script-wide "global" declarations
	// Global variables, when this script is the context a script runs in (its own
	// top-level script by default, or an OSA context).
	std::map<std::string, BoxP> globalVars;
	bool isAppleScript = false;
};
typedef std::shared_ptr<ScriptObject> ScriptP;

struct HandlerValue {
	HandlerDefP def;
	ScriptP owner;
};

struct Frame {
	std::map<std::string, BoxP> locals;
	std::set<std::string> globals;
	ScriptP me;
	ScriptP owner;
	HandlerDefP handler;
	std::optional<Value> result;     // result of the statement being executed
	std::optional<Value> resultVar;  // what the "result" variable holds
};

Value deepCopy(const Value& v);

// The variable values of a script that persist between runs: its properties
// (with the state of script objects it declares), and at the top level its global
// variables.  Values without a stored form are left out.
struct SavedState {
	struct Entry {
		enum Kind {
			Plain,       // value
			Script,      // a script object the script declares: its own state
			HandlerRef,  // the handler named ref of the same script
			ScriptRef,   // the same script object as the entry named ref
		} kind = Plain;
		std::string name;
		bool global = false;
		Value value;
		std::shared_ptr<SavedState> script;
		std::string ref;
	};
	std::vector<Entry> entries;
};

// How Interpreter::execute runs a script.
struct RunOptions {
	// A compiled script that is not a script context: its top-level statements run,
	// its run handler does not, and a script that ends with a definition gives what
	// it defines.
	bool plain = false;
	// What a run handler with a parameter receives; the script itself when empty.
	std::optional<Value> argument;
};

// Date helpers (dates.cpp).  Seconds count from 1904-01-01 00:00 local time.
struct DateParts {
	int year, month, day, hours, minutes, seconds, weekday; // weekday: 1 = Sunday
};
DateParts splitDate(double secs);
double joinDate(long long year, long long month, long long day, long long secsOfDay);

// Helpers used by the value formatter.
std::string formatDate(double secs);
std::string scriptName(const Value& v);
std::string handlerName(const Value& v);
std::string posixToHFS(const std::string& posix);

class Interpreter {
public:
	Interpreter(Host* host, LocaleSettings locale);
	~Interpreter();

	// Compiles and runs a script.  Returns the result (no value if the script produced
	// none).  Throws SyntaxError or ScriptError.
	std::optional<Value> run(const std::string& source);
	// The two steps of run: compiling a script into a script object (throws
	// SyntaxError) and running its run handler (throws ScriptError).
	ScriptP compile(const std::string& source);
	// Runs the script's run handler.  Global variables live in the context, or in
	// the script itself when there is none.
	std::optional<Value> execute(const ScriptP& script, const ScriptP& context = nullptr, const RunOptions& options = RunOptions());
	// Whether the script or one it inherits from has a handler of the lower-case name.
	bool hasHandler(const ScriptP& script, const std::string& lname);
	// Calls such a handler for an event: a handler with positional parameters takes
	// the items of the direct parameter (which must be a list), a handler with
	// labeled ones takes the direct parameter and the labels.
	std::optional<Value> callForEvent(const ScriptP& script, const std::string& lname,
		const std::optional<Value>& direct, const std::vector<std::pair<std::string, Value>>& labels);
	// Called before the first statement and then periodically while a script runs;
	// a non-zero result stops the script with that error number.
	void setActiveHook(std::function<int()> hook) { activeHook_ = std::move(hook); }
	// An empty script object (no properties or handlers) inheriting from parent, or
	// from AppleScript when parent is null.
	ScriptP makeEmptyScript(const std::string& name, const ScriptP& parent);
	ScriptP appleScriptObject() const { return appleScript_; }
	// The persistent variables of a script, and putting them back into a newly
	// compiled instance of it.  Entries that do not match the script are ignored.
	SavedState saveState(const ScriptP& s);
	void restoreState(const ScriptP& s, const SavedState& st);
	// Makes this interpreter the one that formats values on this thread.
	void makeCurrent();

	void setRecursionLimit(int n) { maxDepth_ = n; }
	Host* host() { return host_; }
	const LocaleSettings& locale() const { return locale_; }

	// ---- used by builtins ----
	Value coerce(const Value& v, FourCC cls);
	std::string toText(const Value& v);
	double toNumber(const Value& v);
	long long toInteger(const Value& v);
	bool toBool(const Value& v);
	Value deref(const Value& v);
	unsigned flags() const { return flags_; }
	Value textItemDelimiters() const { return tid_; }
	void setTextItemDelimiters(const Value& v) { tid_ = v; }
	std::vector<std::string> tidList();

	[[noreturn]] void fail(int number, const std::string& msg);
	[[noreturn]] void failAt(const Node* n, int number, const std::string& msg);
	[[noreturn]] void cantMake(const Value& v, const std::string& typeName);

	static Interpreter* current();
	// Source text of a compiled script (.scpt data), with dates written in this
	// interpreter's locale.  Throws ScptError.
	std::string decompile(const std::string& compiled);

private:
	friend struct Builtins;
	Host* host_;
	LocaleSettings locale_;
	ScriptP top_;
	ScriptP appleScript_;
	Frame* frame_ = nullptr;
	std::vector<Value> tell_;
	unsigned flags_;
	Value tid_;
	std::map<std::string, BoxP> globals_;
	ScriptP globalContext_;
	std::function<int()> activeHook_;
	unsigned activeTick_ = 0;
	void checkActive();
	void saveInto(const ScriptP& s, SavedState& st, bool top);
	void restoreInto(const ScriptP& s, const SavedState& st, bool top);
	std::map<std::string, BoxP>& globalMap() { return globalContext_ ? globalContext_->globalVars : globals_; }
	int depth_ = 0;
	int maxDepth_ = 2000;
	size_t curB_ = 0, curE_ = 0;
	unsigned rngState_ = 0;
	bool rngSeeded_ = false;

	// script objects
	ScriptP instantiate(const ScriptDefP& def, Frame* creator, const ScriptP& lexical);
	Value evalFilter(const NodeP& n);
	std::string filterTestText(const NodeP& t);
	void checkCompileTime(const ScriptDefP& def);
	void checkCompileTime(const NodeP& n);
	ScriptP makeAppleScriptObject();

	// statements
	void execBlock(const NodeP& blk);
	void exec(const NodeP& s);
	void execRepeat(const NodeP& s);
	void execTry(const NodeP& s);
	void execError(const NodeP& s);
	void assign(const NodeP& target, const Value& v, const NodeP& stmt);
	void assignVar(const std::string& name, const std::optional<Value>& v);

	// expressions
	Value eval(const NodeP& n);
	std::optional<Value> evalOpt(const NodeP& n);
	Value evalVar(const NodeP& n);
	Value evalProperty(const NodeP& n);
	Value evalElement(const NodeP& n);
	Value evalBinary(const NodeP& n);
	std::optional<Value> evalCall(const NodeP& n);
	std::optional<Value> evalCommand(const NodeP& n);
	// Standard Additions commands that ask the user
	Value displayDialog(const Node* n);
	Value chooseFolder(const Node* n);
	Value dialogParameter(const Node* n, const char* label);
	std::string userCancelledMessage() const { return locale_.britishSpelling ? "User cancelled." : "User canceled."; }
	Value evalFileSpec(const NodeP& n);
	Value evalRefTo(const NodeP& n);
	Value implicitTarget();
	BoxP lookupBox(const std::string& name, bool forWrite);
	BoxP findProperty(const ScriptP& s, const std::string& lname, bool inherit);
	void setCur(const Node* n);
	void setCurSpec(const Node* n);

	// handlers
	std::optional<Value> callHandler(const HandlerDefP& h, const ScriptP& owner, const ScriptP& me,
		const std::vector<Value>& args, const Node* call);
	std::optional<Value> callLabeled(const HandlerDefP& h, const ScriptP& owner, const ScriptP& me,
		const std::optional<Value>& direct, const std::vector<std::pair<std::string, Value>>& labels, const Node* call);
	HandlerDefP findHandler(const ScriptP& s, const std::string& lname, ScriptP* owner);
	void bindPattern(const NodeP& pattern, const Value& v);
	std::optional<Value> runScript(const ScriptP& s, const RunOptions& options);
	std::optional<Value> runIn(const ScriptP& script, const ScriptP& context,
		const std::function<std::optional<Value>()>& body);
	std::optional<Value> lastDefinition(const ScriptP& s);

public:
	// property and element access on values
	Value getProperty(const Value& container, const RecordKey& key, const std::string& lname, const Node* n);
	void setProperty(const Value& container, const RecordKey& key, const std::string& lname, const Value& v, const Node* n);
	Value getElement(const Value& container, const NodeP& n, const Value& k1, const Value& k2);
	Value resolveRef(const RefData& r);
	void setRef(const RefData& r, const Value& v);
	long long count(const Value& v, FourCC cls, const Node* n);
	std::string describeSpec(const NodeP& n, const Value& k1, const Value& k2);

	// operators
	bool equals(const Value& a, const Value& b);
	int compare(const Value& a, const Value& b, const Node* n);
	bool contains(const Value& a, const Value& b);
	bool startsWith(const Value& a, const Value& b, bool ends);
	Value concat(const Value& a, const Value& b);
	Value arith(const std::string& op, const Value& a, const Value& b);

	// dates
	double parseDate(const std::string& s, double base, bool* ok);
};

} // namespace as

#endif
