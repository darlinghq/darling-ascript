// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Statement execution, name resolution, handler calls and script objects.
// Semantics follow the AppleScript Language Guide; details that the guide leaves open
// follow black-box observation of osascript (see corpus/).

#include "runtime.h"
#include "scpt.h"
#include "parser.h"
#include "text.h"

#include <cmath>

namespace as {

namespace {
struct ReturnSignal {
	std::optional<Value> v;
};
struct ExitSignal {};
thread_local Interpreter* g_current = nullptr;

std::string lower(const std::string& s)
{
	std::u32string u = utf8Decode(s);
	for (auto& c : u) c = simpleLower(c);
	return utf8Encode(u);
}

struct FlagsSaver {
	unsigned& ref;
	unsigned saved;
	FlagsSaver(unsigned& r) : ref(r), saved(r) {}
	~FlagsSaver() { ref = saved; }
};
} // namespace

Interpreter* Interpreter::current()
{
	return g_current;
}

std::string ScriptError::messageText() const
{
	if (message) {
		if (message->type == VT::Text) return message->str();
		return humanForm(*message);
	}
	switch (number) {
		case -2700: return "An error has occurred.";
		case -1700: return "Can’t make «script» into type item.";
		case -1728: return "Can’t get «script».";
		case -2753: return "The variable «script» is not defined.";
		case -10006: return "Can’t set «script» to item.";
		case -1708: return "«script» doesn’t understand the “item” message.";
		case -2701: return "Can’t divide «script» by zero.";
		case -128: {
			Interpreter* in = Interpreter::current();
			return in && in->locale().britishSpelling ? "User cancelled." : "User canceled.";
		}
		case -50: return "Parameter error.";
		case -43: return "File «script» wasn’t found.";
		case -1719: return "Can’t get «script». Invalid index.";
		case -2702: return "The result of a numeric operation was too large.";
		case -2706: return "Stack overflow.";
		case -1720: return "Invalid range.";
		case -2755: return "Exit statement was not in a repeat loop.";
	}
	return "An error of type " + std::to_string(number) + " has occurred.";
}

Interpreter::Interpreter(Host* host, LocaleSettings locale)
	: host_(host), locale_(locale), flags_(kDefaultCompareFlags)
{
	tid_ = Value::newList({Value::text("")});
	appleScript_ = makeAppleScriptObject();
}

Interpreter::~Interpreter() {}

ScriptP Interpreter::makeAppleScriptObject()
{
	auto s = std::make_shared<ScriptObject>();
	s->name = "AppleScript";
	s->isAppleScript = true;
	s->parent = Value::missing();
	return s;
}

void Interpreter::fail(int number, const std::string& msg)
{
	ScriptError e;
	e.number = number;
	e.message = Value::text(msg);
	throw e;
}

void Interpreter::failAt(const Node* n, int number, const std::string& msg)
{
	ScriptError e;
	e.number = number;
	e.message = Value::text(msg);
	if (n) {
		e.hasRange = true;
		e.b = n->b;
		e.e = n->specEnd ? n->specEnd : n->e;
	}
	throw e;
}

void Interpreter::cantMake(const Value& v, const std::string& typeName)
{
	ScriptError e;
	e.number = -1700;
	e.message = Value::text("Can’t make " + sourceForm(v) + " into type " + typeName + ".");
	e.from = v;
	const Term* t = termByName(lower(typeName));
	if (t) e.to = Value::cls(t->code);
	throw e;
}

void Interpreter::setCur(const Node* n)
{
	curB_ = n->b;
	curE_ = n->e;
}

void Interpreter::setCurSpec(const Node* n)
{
	curB_ = n->b;
	curE_ = n->specEnd ? n->specEnd : n->e;
}

std::string scriptName(const Value& v)
{
	return v.script ? v.script->name : "";
}

std::string handlerName(const Value& v)
{
	return v.handler && v.handler->def ? v.handler->def->name : "";
}

std::string posixToHFS(const std::string& posix)
{
	Interpreter* in = Interpreter::current();
	std::string vol = in ? in->host()->bootVolumeName() : "Macintosh HD";
	std::string p = in ? in->host()->canonicalPath(posix) : posix;
	std::string out = vol;
	if (p.compare(0, 9, "/Volumes/") == 0) {
		out.clear();
		p = p.substr(9);
		for (char c : p) out += c == '/' ? ':' : c;
		return out;
	}
	for (char c : p) out += c == '/' ? ':' : c;
	return out;
}

static std::string paramList(const HandlerDefP& h)
{
	std::string s = "{";
	for (size_t i = 0; i < h->params.size(); i++) {
		if (i) s += ", ";
		s += h->params[i]->k == NK::Var ? h->params[i]->name : "…";
	}
	return s + "}";
}

// ---- running a script ----

void Interpreter::makeCurrent()
{
	g_current = this;
}

std::string Interpreter::decompile(const std::string& compiled)
{
	g_current = this;
	return decompileScript(compiled);
}

ScriptP Interpreter::compile(const std::string& source)
{
	g_current = this;
	ScriptDefP def = parseScript(source);
	checkCompileTime(def);
	ScriptP s = instantiate(def, nullptr, nullptr);
	s->parent.type = VT::Script;
	s->parent.script = appleScript_;
	return s;
}

std::optional<Value> Interpreter::execute(const ScriptP& script, const ScriptP& context, const RunOptions& options)
{
	return runIn(script, context, [&]() { return runScript(script, options); });
}

bool Interpreter::hasHandler(const ScriptP& script, const std::string& lname)
{
	return findHandler(script, lname, nullptr) != nullptr;
}

std::optional<Value> Interpreter::callForEvent(const ScriptP& script, const std::string& lname,
	const std::optional<Value>& direct, const std::vector<std::pair<std::string, Value>>& labels)
{
	return runIn(script, nullptr, [&]() -> std::optional<Value> {
		ScriptP owner;
		HandlerDefP h = findHandler(script, lname, &owner);
		if (!h) fail(-1708, "«script» doesn’t understand the “" + lname + "” message.");
		if (h->labeled) return callLabeled(h, owner, script, direct, labels, nullptr);
		std::vector<Value> args;
		if (direct) {
			// run, open, quit, idle and reopen take the direct parameter as it is
			bool whole = lname == "open" || lname == "quit" || lname == "idle" || lname == "reopen";
			if (whole) {
				if (!h->params.empty()) args.push_back(*direct);
			} else if (direct->type == VT::List) {
				args = direct->list->items;
			} else {
				ScriptError e;
				e.number = -1721;
				e.noRange = true;
				e.message = Value::text(sourceForm(*direct) + " doesn’t match the parameters " + paramList(h) + " for " + h->name + ".");
				throw e;
			}
		}
		return callHandler(h, owner, script, args, nullptr);
	});
}

std::optional<Value> Interpreter::runIn(const ScriptP& script, const ScriptP& context,
	const std::function<std::optional<Value>()>& body)
{
	g_current = this;
	ScriptP savedTop = top_, savedContext = globalContext_;
	Value savedParent = script->parent;
	// A script that inherits from AppleScript (it declares no parent of its own)
	// inherits from the context while it runs, so it sees the context's properties
	// and handlers.
	bool reparent = context && context != script && script->parent.type == VT::Script && script->parent.script == appleScript_;
	if (reparent) {
		script->parent.type = VT::Script;
		script->parent.script = context;
	}
	globalContext_ = context ? context : script;
	top_ = script;
	auto restore = [&]() {
		if (reparent) script->parent = savedParent;
		globalContext_ = savedContext;
		top_ = savedTop;
	};
	try {
		checkActive();
		std::optional<Value> r = body();
		restore();
		return r;
	} catch (ScriptError& e) {
		restore();
		// errors raised without a location point at the last evaluated part of the script
		if (!e.hasRange && !e.noRange) {
			e.hasRange = true;
			e.b = curB_;
			e.e = curE_;
		}
		throw;
	} catch (...) {
		restore();
		throw;
	}
}

void Interpreter::checkActive()
{
	if (!activeHook_) return;
	int err = activeHook_();
	if (err) {
		ScriptError e;
		e.number = err;
		throw e;
	}
}

ScriptP Interpreter::makeEmptyScript(const std::string& name, const ScriptP& parent)
{
	g_current = this;
	ScriptP s = instantiate(parseScript(""), nullptr, nullptr);
	s->name = name;
	s->parent.type = VT::Script;
	s->parent.script = parent ? parent : appleScript_;
	return s;
}

// ---- persistent state ----

namespace {

bool storable(const Value& v)
{
	switch (v.type) {
		case VT::Script: case VT::Handler: case VT::Reference: return false;
		case VT::List:
			for (auto& x : v.list->items) if (!storable(x)) return false;
			return true;
		case VT::Record:
			for (auto& f : v.rec->fields) if (!storable(f.second)) return false;
			return true;
		default: return true;
	}
}

} // namespace

SavedState Interpreter::saveState(const ScriptP& s)
{
	SavedState st;
	saveInto(s, st, true);
	return st;
}

void Interpreter::saveInto(const ScriptP& s, SavedState& st, bool top)
{
	std::map<std::string, std::string> display;
	std::map<std::string, ScriptDefP> declared;
	if (s->def) {
		for (auto& n : s->def->order) display[lower(n)] = n;
		for (auto& sc : s->def->scripts) declared[lower(sc.first)] = sc.second;
	}
	auto nameOf = [&](const std::string& ln) {
		auto it = display.find(ln);
		return it == display.end() ? ln : it->second;
	};
	// script objects the script declares, by object
	std::map<const ScriptObject*, std::string> children;
	for (auto& ln : s->propOrder) {
		auto d = declared.find(ln);
		const BoxP& b = s->props[ln];
		if (d != declared.end() && b->defined && b->v.type == VT::Script && b->v.script->def == d->second && b->v.script->lexical == s)
			children[b->v.script.get()] = ln;
	}
	for (auto& ln : s->propOrder) {
		const BoxP& b = s->props[ln];
		if (!b->defined) continue;
		SavedState::Entry e;
		e.name = nameOf(ln);
		const Value& v = b->v;
		if (v.type == VT::Script) {
			auto c = children.find(v.script.get());
			if (c == children.end()) continue;
			if (c->second == ln) {
				e.kind = SavedState::Entry::Script;
				e.script = std::make_shared<SavedState>();
				saveInto(v.script, *e.script, false);
			} else {
				e.kind = SavedState::Entry::ScriptRef;
				e.ref = nameOf(c->second);
			}
		} else if (v.type == VT::Handler) {
			if (v.handler->owner != s) continue;
			auto h = s->handlers.find(lower(v.handler->def->name));
			if (h == s->handlers.end() || h->second != v.handler->def) continue;
			e.kind = SavedState::Entry::HandlerRef;
			e.ref = v.handler->def->name;
		} else if (storable(v)) {
			e.value = v;
		} else {
			continue;
		}
		st.entries.push_back(e);
	}
	if (top) {
		for (auto& g : s->globalVars) {
			if (!g.second->defined || !storable(g.second->v)) continue;
			SavedState::Entry e;
			e.name = g.first;
			e.global = true;
			e.value = g.second->v;
			st.entries.push_back(e);
		}
	}
}

void Interpreter::restoreState(const ScriptP& s, const SavedState& st)
{
	restoreInto(s, st, true);
}

void Interpreter::restoreInto(const ScriptP& s, const SavedState& st, bool top)
{
	auto prop = [&](const std::string& name) -> BoxP {
		auto it = s->props.find(lower(name));
		return it == s->props.end() ? nullptr : it->second;
	};
	// script objects first, so that references to them can be resolved
	for (auto& e : st.entries) {
		if (e.kind != SavedState::Entry::Script || !e.script) continue;
		BoxP b = prop(e.name);
		if (b && b->defined && b->v.type == VT::Script && b->v.script->lexical == s)
			restoreInto(b->v.script, *e.script, false);
	}
	for (auto& e : st.entries) {
		Value v;
		switch (e.kind) {
			case SavedState::Entry::Script:
				continue;
			case SavedState::Entry::Plain:
				v = e.value;
				break;
			case SavedState::Entry::HandlerRef: {
				auto h = s->handlers.find(lower(e.ref));
				if (h == s->handlers.end()) continue;
				v.type = VT::Handler;
				v.handler = std::make_shared<HandlerValue>();
				v.handler->def = h->second;
				v.handler->owner = s;
				break;
			}
			case SavedState::Entry::ScriptRef: {
				BoxP target = prop(e.ref);
				if (!target || !target->defined || target->v.type != VT::Script) continue;
				v = target->v;
				break;
			}
		}
		BoxP b = e.global ? nullptr : prop(e.name);
		if (!b) {
			// names that are not properties are global variables of the top-level script
			if (!top) continue;
			BoxP& g = s->globalVars[lower(e.name)];
			if (!g) g = std::make_shared<Box>();
			b = g;
		}
		b->v = v;
		b->defined = true;
	}
}

std::optional<Value> Interpreter::run(const std::string& source)
{
	return execute(compile(source));
}

// Work the compiler does beyond parsing: date literals with a constant text become
// dates when the script is compiled, so a text that is not a date is a compile error.
void Interpreter::checkCompileTime(const ScriptDefP& def)
{
	if (!def) return;
	for (auto& p : def->properties) checkCompileTime(p.second);
	for (auto& sc : def->scripts) checkCompileTime(sc.second);
	for (auto& h : def->handlers) {
		checkCompileTime(h.second->body);
		for (auto& p : h.second->params) checkCompileTime(p);
	}
	checkCompileTime(def->runBody);
}

void Interpreter::checkCompileTime(const NodeP& n)
{
	if (!n) return;
	if (n->k == NK::FileSpec && n->name == "date" && !n->cont && !n->kids.empty() && n->kids[0]
		&& n->kids[0]->k == NK::Literal && n->kids[0]->lit.type == VT::Text) {
		bool ok = false;
		parseDate(n->kids[0]->lit.str(), host_->now(), &ok);
		if (!ok)
			throw SyntaxError{"Invalid date and time date " + n->kids[0]->lit.str() + ".", n->b, n->e, -30720};
	}
	for (auto& k : n->kids) checkCompileTime(k);
	checkCompileTime(n->cont);
	for (auto& l : n->labels) checkCompileTime(l.second);
	if (n->script) checkCompileTime(n->script);
}

std::optional<Value> Interpreter::lastDefinition(const ScriptP& s)
{
	std::string ln = lower(s->def->lastName);
	Value v;
	switch (s->def->lastKind) {
		case ScriptDef::Last::Handler: {
			auto h = s->handlers.find(ln);
			if (h == s->handlers.end()) return std::nullopt;
			v.type = VT::Handler;
			v.handler = std::make_shared<HandlerValue>();
			v.handler->def = h->second;
			v.handler->owner = s;
			return v;
		}
		case ScriptDef::Last::Script:
		case ScriptDef::Last::Property: {
			auto p = s->props.find(ln);
			if (p == s->props.end() || !p->second->defined) return std::nullopt;
			return p->second->v;
		}
		default:
			return std::nullopt;
	}
}

std::optional<Value> Interpreter::runScript(const ScriptP& s, const RunOptions& options)
{
	auto it = s->handlers.find("run");
	if (!options.plain && it != s->handlers.end()) {
		HandlerDefP h = it->second;
		std::vector<Value> args;
		if (!h->params.empty()) {
			Value self;
			self.type = VT::Script;
			self.script = s;
			Value arg = options.argument ? *options.argument : self;
			// "on run {x, y}" takes the items of the list, which must be long enough
			const NodeP& p = h->params[0];
			if (p->k == NK::ListLit && arg.type == VT::List && arg.list->items.size() < p->kids.size()) {
				std::string names;
				for (auto& k : p->kids)
					names += (names.empty() ? "" : ", ") + (k->k == NK::Var ? k->name : std::string("…"));
				ScriptError e;
				e.number = -1721;
				e.noRange = true;
				e.message = Value::text(sourceForm(arg) + " doesn’t match the parameters {" + names + "} for run.");
				throw e;
			}
			args.push_back(arg);
		}
		return callHandler(h, s, s, args, nullptr);
	}
	Frame f;
	f.me = s;
	f.owner = s;
	Frame* saved = frame_;
	frame_ = &f;
	std::vector<Value> savedTell;
	savedTell.swap(tell_);
	try {
		if (s->def && s->def->runBody)
			execBlock(s->def->runBody);
	} catch (ReturnSignal& r) {
		frame_ = saved;
		tell_.swap(savedTell);
		return r.v;
	} catch (ExitSignal&) {
		frame_ = saved;
		tell_.swap(savedTell);
		ScriptError e;
		e.number = -2755;
		e.noRange = true;
		throw e;
	} catch (...) {
		frame_ = saved;
		tell_.swap(savedTell);
		throw;
	}
	frame_ = saved;
	tell_.swap(savedTell);
	if (options.plain && s->def && s->def->lastKind != ScriptDef::Last::Statement)
		return lastDefinition(s);
	return f.result;
}

ScriptP Interpreter::instantiate(const ScriptDefP& def, Frame* creator, const ScriptP& lexical)
{
	auto s = std::make_shared<ScriptObject>();
	s->name = def->name;
	s->def = def;
	s->handlers = def->handlers;
	s->lexical = lexical;
	s->parent.type = VT::Script;
	s->parent.script = appleScript_;
	// script-wide global declarations in the top-level code
	if (def->runBody)
		for (auto& st : def->runBody->kids)
			if (st->k == NK::Global)
				for (auto& g : st->names) s->globals.insert(lower(g));
	// Property initialisers run in a frame that sees the creator's variables.
	Frame f;
	if (creator) f.locals = creator->locals;
	f.me = s;
	f.owner = s;
	Frame* saved = frame_;
	frame_ = &f;
	try {
		size_t pi = 0, si = 0;
		for (const std::string& name : def->order) {
			std::string ln = lower(name);
			Value v;
			if (pi < def->properties.size() && def->properties[pi].first == name) {
				v = eval(def->properties[pi].second);
				pi++;
			} else if (si < def->scripts.size() && def->scripts[si].first == name) {
				ScriptP child = instantiate(def->scripts[si].second, &f, s);
				v.type = VT::Script;
				v.script = child;
				si++;
			}
			if (ln == "parent") {
				s->parent = v;
				continue;
			}
			auto box = std::make_shared<Box>();
			box->v = v;
			box->defined = true;
			s->props[ln] = box;
			s->propOrder.push_back(ln);
		}
	} catch (...) {
		frame_ = saved;
		throw;
	}
	frame_ = saved;
	return s;
}

// ---- name resolution ----

BoxP Interpreter::findProperty(const ScriptP& s, const std::string& lname, bool inherit)
{
	for (ScriptP x = s; x; ) {
		auto it = x->props.find(lname);
		if (it != x->props.end()) return it->second;
		if (!inherit || x->parent.type != VT::Script) break;
		x = x->parent.script;
	}
	return nullptr;
}

BoxP Interpreter::lookupBox(const std::string& name, bool forWrite)
{
	std::string ln = lower(name);
	Frame* f = frame_;
	auto it = f->locals.find(ln);
	if (it != f->locals.end()) return it->second;
	bool isGlobal = f->globals.count(ln) > 0;
	if (!isGlobal)
		for (ScriptP s = f->owner; s; s = s->lexical)
			if (s->globals.count(ln)) { isGlobal = true; break; }
	if (isGlobal) {
		BoxP& g = globalMap()[ln];
		if (!g) g = std::make_shared<Box>();
		return g;
	}
	for (ScriptP s = f->owner; s; s = s->lexical) {
		BoxP b = findProperty(s, ln, true);
		if (b) return b;
	}
	if (forWrite) {
		auto b = std::make_shared<Box>();
		f->locals[ln] = b;
		return b;
	}
	// a global declared elsewhere (e.g. in a handler that already ran)
	auto& globals = globalMap();
	auto g = globals.find(ln);
	if (g != globals.end() && g->second->defined) return g->second;
	return nullptr;
}

HandlerDefP Interpreter::findHandler(const ScriptP& s, const std::string& lname, ScriptP* owner)
{
	for (ScriptP x = s; x; ) {
		auto it = x->handlers.find(lname);
		if (it != x->handlers.end()) {
			if (owner) *owner = x;
			return it->second;
		}
		if (x->parent.type != VT::Script) break;
		x = x->parent.script;
	}
	return nullptr;
}

void Interpreter::assignVar(const std::string& name, const std::optional<Value>& v)
{
	BoxP b = lookupBox(name, true);
	if (v) {
		b->v = *v;
		b->defined = true;
	} else {
		b->defined = false;
	}
}

Value Interpreter::evalVar(const NodeP& n)
{
	setCur(n.get());
	BoxP b = lookupBox(n->name, false);
	if (b && b->defined) return b->v;
	std::string ln = lower(n->name);
	if (!b) {
		// handlers are values too
		for (ScriptP s = frame_->owner; s; s = s->lexical) {
			ScriptP owner;
			HandlerDefP h = findHandler(s, ln, &owner);
			if (h) {
				Value v;
				v.type = VT::Handler;
				v.handler = std::make_shared<HandlerValue>();
				v.handler->def = h;
				v.handler->owner = owner;
				return v;
			}
		}
		if (n->name == "AppleScript") {
			Value v;
			v.type = VT::Script;
			v.script = appleScript_;
			return v;
		}
		if (n->name == "current application") return Value::constant(fcc("cura"));
	}
	failAt(n.get(), -2753, "The variable " + n->name + " is not defined.");
}

Value Interpreter::implicitTarget()
{
	if (!tell_.empty()) return tell_.back();
	Value v;
	v.type = VT::Script;
	v.script = frame_->me;
	return v;
}

// ---- statements ----

void Interpreter::execBlock(const NodeP& blk)
{
	for (const NodeP& s : blk->kids)
		exec(s);
}

void Interpreter::exec(const NodeP& s)
{
	if (activeHook_ && (++activeTick_ & 63) == 0) checkActive();
	Frame* f = frame_;
	switch (s->k) {
		case NK::Block:
			execBlock(s);
			return;
		case NK::ExprStmt: {
			f->result.reset();
			std::optional<Value> v = evalOpt(s->kids[0]);
			f->result = v;
			if (v) f->resultVar = v;
			return;
		}
		case NK::Set: {
			f->result.reset();
			std::optional<Value> v = evalOpt(s->kids[1]);
			if (!v) {
				if (s->kids[0]->k == NK::Var) { assignVar(s->kids[0]->name, v); return; }
				fail(-2763, "No result was returned from some part of this expression.");
			}
			assign(s->kids[0], *v, s);
			f->result = v;
			f->resultVar = v;
			return;
		}
		case NK::Copy: {
			f->result.reset();
			std::optional<Value> v = evalOpt(s->kids[0]);
			if (!v) fail(-2763, "No result was returned from some part of this expression.");
			Value c = deepCopy(*v);
			assign(s->kids[1], c, s);
			f->result = c;
			f->resultVar = c;
			return;
		}
		case NK::Return: {
			std::optional<Value> v;
			if (!s->kids.empty()) v = evalOpt(s->kids[0]);
			f->result = v;
			throw ReturnSignal{v};
		}
		case NK::If: {
			f->result.reset();
			size_t i = 0;
			for (; i + 1 < s->kids.size(); i += 2) {
				Value c = eval(s->kids[i]);
				if (toBool(c)) {
					execBlock(s->kids[i + 1]);
					return;
				}
			}
			if (i < s->kids.size()) execBlock(s->kids[i]);
			return;
		}
		case NK::RepeatForever: case NK::RepeatTimes: case NK::RepeatWhile: case NK::RepeatUntil:
		case NK::RepeatWith: case NK::RepeatIn:
			f->result.reset();
			execRepeat(s);
			return;
		case NK::Exit:
			throw ExitSignal{};
		case NK::Try:
			f->result.reset();
			execTry(s);
			return;
		case NK::Error:
			execError(s);
			return;
		case NK::Tell: {
			f->result.reset();
			Value target = eval(s->kids[0]);
			tell_.push_back(target);
			try {
				execBlock(s->kids[1]);
			} catch (...) {
				tell_.pop_back();
				throw;
			}
			tell_.pop_back();
			return;
		}
		case NK::Considering: {
			f->result.reset();
			FlagsSaver fs(flags_);
			flags_ = (flags_ | s->flagsOn) & ~s->flagsOff;
			execBlock(s->kids[0]);
			return;
		}
		case NK::Global:
			for (auto& g : s->names) f->globals.insert(lower(g));
			return;
		case NK::Local:
			for (auto& l : s->names) {
				auto b = std::make_shared<Box>();
				f->locals[lower(l)] = b;
			}
			return;
		case NK::ScriptStmt: {
			ScriptP child = instantiate(s->script, f, f->owner);
			Value v;
			v.type = VT::Script;
			v.script = child;
			if (s->name.empty()) {
				f->result = v;
				f->resultVar = v;
			} else {
				assignVar(s->name, v);
			}
			return;
		}
		case NK::Nop:
			return;
		default:
			break;
	}
	f->result = evalOpt(s);
}

void Interpreter::execRepeat(const NodeP& s)
{
	const NodeP& body = s->kids.back();
	auto runBody = [&]() -> bool {
		try {
			execBlock(body);
		} catch (ExitSignal&) {
			return false;
		}
		return true;
	};
	switch (s->k) {
		case NK::RepeatForever:
			while (runBody()) {}
			return;
		case NK::RepeatTimes: {
			long long n = toInteger(eval(s->kids[0]));
			for (long long i = 0; i < n; i++)
				if (!runBody()) return;
			return;
		}
		case NK::RepeatWhile:
			while (toBool(eval(s->kids[0])))
				if (!runBody()) return;
			return;
		case NK::RepeatUntil:
			while (!toBool(eval(s->kids[0])))
				if (!runBody()) return;
			return;
		case NK::RepeatWith: {
			long long from = toInteger(eval(s->kids[0]));
			long long to = toInteger(eval(s->kids[1]));
			long long by = s->kids[2] ? toInteger(eval(s->kids[2])) : 1;
			bool any = false;
			for (long long i = from; by >= 0 ? i <= to : i >= to; i += by) {
				any = true;
				assignVar(s->name, Value::integer(i));
				if (!runBody()) return;
			}
			if (!any) assignVar(s->name, std::nullopt);
			return;
		}
		case NK::RepeatIn: {
			Value list = deref(eval(s->kids[0]));
			long long n = count(list, fcc("cobj"), s.get());
			for (long long i = 1; i <= n; i++) {
				Value r;
				r.type = VT::Reference;
				r.ref = std::make_shared<RefData>();
				r.ref->form = RefForm::Index;
				r.ref->elemClass = fcc("cobj");
				r.ref->elemName = "item";
				r.ref->container = list;
				r.ref->key = Value::integer(i);
				assignVar(s->name, r);
				if (!runBody()) return;
			}
			return;
		}
		default:
			return;
	}
}

void Interpreter::execTry(const NodeP& s)
{
	std::vector<Value> savedTell = tell_;
	unsigned savedFlags = flags_;
	int savedDepth = depth_;
	try {
		execBlock(s->kids[0]);
	} catch (ScriptError& e) {
		tell_ = savedTell;
		flags_ = savedFlags;
		depth_ = savedDepth;
		if (s->kids.size() < 2) return;
		for (size_t i = 0; i < s->labels.size(); i++) {
			const std::string& what = s->labels[i].first;
			const std::string& var = s->names[i];
			std::optional<Value> v;
			if (what == "message") v = e.message ? *e.message : Value::text(e.messageText());
			else if (what == "number") v = Value::integer(e.number);
			// absent parts read as the current script, an empty list and "item" (observed)
			else if (what == "from") {
				if (e.from) v = e.from;
				else { Value me; me.type = VT::Script; me.script = frame_->me; v = me; }
			}
			else if (what == "partial") v = e.partial ? *e.partial : Value::newList();
			else if (what == "to") v = e.to ? *e.to : Value::cls(fcc("cobj"));
			assignVar(var, v);
		}
		frame_->result.reset();
		execBlock(s->kids[1]);
	}
}

void Interpreter::execError(const NodeP& s)
{
	ScriptError e;
	const Node* rangeNode = s.get();
	for (auto& l : s->labels) {
		Value v = eval(l.second);
		if (l.first == "message") { e.message = v; rangeNode = l.second.get(); }
		else if (l.first == "number") e.number = (int) toInteger(v);
		else if (l.first == "from") e.from = v;
		else if (l.first == "partial") e.partial = v;
		else if (l.first == "to") e.to = v;
	}
	e.hasRange = true;
	e.b = rangeNode->b;
	e.e = rangeNode->e;
	e.fromApplication = true;
	throw e;
}

// ---- assignment ----

void Interpreter::assign(const NodeP& target, const Value& v, const NodeP& stmt)
{
	auto cantSet = [&](const std::string& what) {
		ScriptError e;
		e.number = -10006;
		e.message = Value::text("Can’t set " + what + " to " + sourceForm(v) + ".");
		e.hasRange = true;
		e.b = stmt->b;
		e.e = stmt->e;
		throw e;
	};
	switch (target->k) {
		case NK::Var:
			assignVar(target->name, v);
			return;
		case NK::Result:
			frame_->resultVar = v;
			return;
		case NK::ListLit: {
			Value l = coerce(v, fcc("list"));
			for (size_t i = 0; i < target->kids.size(); i++) {
				if (i >= l.list->items.size()) {
					ScriptError e;
					e.number = -1728;
					e.message = Value::text("Can’t get item " + std::to_string(i + 1) + " of " + sourceForm(l) + ".");
					e.hasRange = true;
					e.b = stmt->b;
					e.e = stmt->e;
					throw e;
				}
				assign(target->kids[i], l.list->items[i], stmt);
			}
			return;
		}
		case NK::RecordLit: {
			Value r = deref(v);
			for (size_t i = 0; i < target->kids.size(); i++) {
				Value item = getProperty(r, target->keys[i], lower(target->keys[i].label), target.get());
				assign(target->kids[i], item, stmt);
			}
			return;
		}
		case NK::Property: {
			Value cont = target->cont ? eval(target->cont) : implicitTarget();
			std::string ln = target->key.code ? "" : lower(target->key.label);
			if (target->key.code == fcc("pcnt")) {
				if (cont.type == VT::Reference) { setRef(*cont.ref, v); return; }
				if (target->cont && target->cont->k == NK::Var) { assignVar(target->cont->name, v); return; }
			}
			if (target->key.code == fcc("end ") || target->key.code == fcc("bgng")) {
				Value l = deref(cont);
				if (l.type != VT::List) cantSet(recordLabel(target->key) + " of " + sourceForm(l));
				if (target->key.code == fcc("end ")) l.list->items.push_back(v);
				else l.list->items.insert(l.list->items.begin(), v);
				return;
			}
			try {
				setProperty(cont, target->key, ln, v, target.get());
			} catch (ScriptError& e) {
				if (e.number == -10006) { e.hasRange = true; e.b = stmt->b; e.e = stmt->e; }
				throw;
			}
			return;
		}
		case NK::Element: {
			Value cont = target->cont ? eval(target->cont) : implicitTarget();
			Value k1 = target->kids.size() > 0 ? eval(target->kids[0]) : Value();
			Value k2 = target->kids.size() > 1 ? eval(target->kids[1]) : Value();
			Value c = deref(cont);
			std::string desc = describeSpec(target, k1, k2) + " of " + sourceForm(c);
			if (c.type != VT::List) cantSet(desc);
			auto& items = c.list->items;
			long long n = (long long) items.size();
			long long idx;
			switch (target->form) {
				case ElemForm::Index: idx = toInteger(k1); break;
				case ElemForm::Last: idx = -1; break;
				case ElemForm::Middle: idx = (n + 1) / 2; break;
				case ElemForm::Some: idx = n ? 1 + (long long)(rand() % n) : 0; break;
				default: cantSet(desc);
			}
			if (target->code != fcc("cobj")) cantSet(desc);
			if (idx < 0) idx += n + 1;
			if (idx < 1 || idx > n) cantSet(desc);
			items[idx - 1] = v;
			return;
		}
		default:
			fail(-10003, "Access not allowed.");
	}
}

// ---- handler calls ----

void Interpreter::bindPattern(const NodeP& pattern, const Value& v)
{
	if (pattern->k == NK::Var) {
		auto b = std::make_shared<Box>();
		b->v = v;
		b->defined = true;
		frame_->locals[lower(pattern->name)] = b;
		return;
	}
	if (pattern->k == NK::ListLit) {
		Value l = coerce(v, fcc("list"));
		for (size_t i = 0; i < pattern->kids.size(); i++) {
			if (i >= l.list->items.size())
				fail(-1728, "Can’t get item " + std::to_string(i + 1) + " of " + sourceForm(l) + ".");
			bindPattern(pattern->kids[i], l.list->items[i]);
		}
		return;
	}
	if (pattern->k == NK::RecordLit) {
		Value r = deref(v);
		for (size_t i = 0; i < pattern->kids.size(); i++)
			bindPattern(pattern->kids[i], getProperty(r, pattern->keys[i], lower(pattern->keys[i].label), pattern.get()));
		return;
	}
}

std::optional<Value> Interpreter::callHandler(const HandlerDefP& h, const ScriptP& owner, const ScriptP& me,
	const std::vector<Value>& args, const Node* call)
{
	if (h->labeled) {
		std::optional<Value> direct;
		if (!args.empty()) direct = args[0];
		return callLabeled(h, owner, me, direct, {}, call);
	}
	if (args.size() < h->params.size()) {
		Value l = Value::newList(args);
		if (call) failAt(call, -1721, sourceForm(l) + " doesn’t match the parameters " + paramList(h) + " for " + h->name + ".");
		fail(-1721, sourceForm(l) + " doesn’t match the parameters " + paramList(h) + " for " + h->name + ".");
	}
	if (depth_ >= maxDepth_) {
		ScriptError e;
		e.number = -2706;
		e.message = Value::text("Stack overflow.");
		throw e;
	}
	Frame f;
	f.me = me;
	f.owner = owner;
	f.handler = h;
	Frame* saved = frame_;
	frame_ = &f;
	std::vector<Value> savedTell;
	savedTell.swap(tell_);
	depth_++;
	std::optional<Value> result;
	try {
		for (size_t i = 0; i < h->params.size(); i++)
			bindPattern(h->params[i], args[i]);
		execBlock(h->body);
		result = f.result;
	} catch (ReturnSignal& r) {
		result = r.v;
	} catch (ExitSignal&) {
		depth_--;
		frame_ = saved;
		tell_.swap(savedTell);
		ScriptError e;
		e.number = -2755;
		e.noRange = true;
		throw e;
	} catch (...) {
		depth_--;
		frame_ = saved;
		tell_.swap(savedTell);
		throw;
	}
	depth_--;
	frame_ = saved;
	tell_.swap(savedTell);
	return result;
}

std::optional<Value> Interpreter::callLabeled(const HandlerDefP& h, const ScriptP& owner, const ScriptP& me,
	const std::optional<Value>& direct, const std::vector<std::pair<std::string, Value>>& labels, const Node* call)
{
	if (!h->labeled) {
		std::vector<Value> args;
		if (direct) args.push_back(*direct);
		return callHandler(h, owner, me, args, call);
	}
	if (depth_ >= maxDepth_) {
		ScriptError e;
		e.number = -2706;
		e.message = Value::text("Stack overflow.");
		throw e;
	}
	auto missing = [&](const std::string& p) {
		if (call) failAt(call, -1701, "The " + p + " parameter is missing for " + h->name + ".");
		fail(-1701, "The " + p + " parameter is missing for " + h->name + ".");
	};
	std::vector<std::pair<NodeP, Value>> binds;
	if (h->direct) {
		if (!direct) missing("direct");
		binds.push_back({h->direct, *direct});
	}
	for (auto& lp : h->labelParams) {
		bool found = false;
		for (auto& l : labels)
			if (l.first == lp.first) { binds.push_back({lp.second, l.second}); found = true; break; }
		if (!found) missing(lp.first);
	}
	for (auto& gp : h->givenParams) {
		bool found = false;
		for (auto& l : labels)
			if (l.first.compare(0, 6, "given:") == 0 && lower(l.first.substr(6)) == lower(gp.first)) {
				binds.push_back({gp.second, l.second});
				found = true;
				break;
			}
		if (!found) missing(gp.first);
	}
	Frame f;
	f.me = me;
	f.owner = owner;
	f.handler = h;
	Frame* saved = frame_;
	frame_ = &f;
	std::vector<Value> savedTell;
	savedTell.swap(tell_);
	depth_++;
	std::optional<Value> result;
	try {
		for (auto& b : binds) bindPattern(b.first, b.second);
		execBlock(h->body);
		result = f.result;
	} catch (ReturnSignal& r) {
		result = r.v;
	} catch (...) {
		depth_--;
		frame_ = saved;
		tell_.swap(savedTell);
		throw;
	}
	depth_--;
	frame_ = saved;
	tell_.swap(savedTell);
	return result;
}

std::optional<Value> Interpreter::evalCall(const NodeP& n)
{
	// evaluate the arguments first
	std::vector<Value> args;
	std::optional<Value> direct;
	std::vector<std::pair<std::string, Value>> labels;
	if (n->k == NK::Call) {
		for (auto& a : n->kids) args.push_back(eval(a));
	} else {
		if (n->kids[0]) direct = eval(n->kids[0]);
		for (auto& l : n->labels) labels.push_back({l.first, eval(l.second)});
	}
	std::string ln = lower(n->name);
	auto invoke = [&](const HandlerDefP& h, const ScriptP& owner, const ScriptP& me) {
		std::optional<Value> r = n->k == NK::Call ? callHandler(h, owner, me, args, n.get())
			: callLabeled(h, owner, me, direct, labels, n.get());
		setCur(n.get());
		return r;
	};
	auto callValue = [&](const Value& hv) {
		return invoke(hv.handler->def, hv.handler->owner, frame_->me);
	};
	auto notUnderstood = [&](const Value& target) {
		std::string who = target.type == VT::Script ? sourceForm(target) : sourceForm(target);
		if (target.type == VT::Script && target.script && target.script->name.empty()) who = "«script»";
		try {
			failAt(n.get(), -1708, who + " doesn’t understand the “" + n->name + "” message.");
		} catch (ScriptError& e) {
			e.fromApplication = true;
			throw;
		}
	};
	Value target;
	bool explicitTarget = false;
	if (n->cont) {
		target = deref(eval(n->cont));
		explicitTarget = true;
	} else if (!tell_.empty()) {
		target = tell_.back();
		explicitTarget = true;
		if (target.type == VT::Script && target.script == frame_->me) explicitTarget = false;
	}
	if (explicitTarget) {
		if (target.type == VT::Script) {
			ScriptP owner;
			HandlerDefP h = findHandler(target.script, ln, &owner);
			if (h) return invoke(h, owner, target.script);
			BoxP b = findProperty(target.script, ln, true);
			if (b && b->defined && b->v.type == VT::Handler) return callValue(b->v);
		}
		notUnderstood(target);
	}
	// unqualified: me, its parents, then enclosing scripts
	{
		ScriptP owner;
		HandlerDefP h = findHandler(frame_->me, ln, &owner);
		if (h) return invoke(h, owner, frame_->me);
		for (ScriptP s = frame_->owner; s; s = s->lexical) {
			h = findHandler(s, ln, &owner);
			if (h) return invoke(h, owner, s);
		}
	}
	BoxP b = lookupBox(n->name, false);
	if (b && b->defined && b->v.type == VT::Handler) return callValue(b->v);
	Value me;
	me.type = VT::Script;
	me.script = frame_->me;
	notUnderstood(me);
	__builtin_unreachable();
}

// ---- expressions ----

Value Interpreter::eval(const NodeP& n)
{
	std::optional<Value> v = evalOpt(n);
	if (!v) {
		ScriptError e;
		e.number = -2763;
		e.message = Value::text("No result was returned from some part of this expression.");
		throw e;
	}
	return *v;
}

std::optional<Value> Interpreter::evalOpt(const NodeP& n)
{
	switch (n->k) {
		case NK::Literal:
			setCur(n.get());
			return n->lit;
		case NK::ListLit: {
			std::vector<Value> items;
			for (auto& k : n->kids) items.push_back(eval(k));
			setCur(n.get());
			return Value::newList(std::move(items));
		}
		case NK::RecordLit: {
			Value r = Value::newRecord();
			for (size_t i = 0; i < n->kids.size(); i++) {
				Value v = eval(n->kids[i]);
				if (!r.rec->find(n->keys[i]))
					r.rec->fields.push_back({n->keys[i], v});
			}
			setCur(n.get());
			return r;
		}
		case NK::Var:
			return evalVar(n);
		case NK::Me: {
			setCur(n.get());
			Value v;
			v.type = VT::Script;
			v.script = frame_->me;
			return v;
		}
		case NK::It:
			setCur(n.get());
			return implicitTarget();
		case NK::Result:
			setCur(n.get());
			if (!frame_->resultVar) failAt(n.get(), -2753, "The variable result is not defined.");
			return *frame_->resultVar;
		case NK::Binary:
			return evalBinary(n);
		case NK::Unary: {
			Value x = eval(n->kids[0]);
			if (n->op == "not") return Value::boolean(!toBool(x));
			if (n->op == "+") return arith("+", Value::integer(0), x);
			Value d = deref(x);
			if (d.type == VT::Integer) return Value::number(-double(d.i)).type == VT::Integer ? Value::integer(-d.i) : Value::real(-double(d.i));
			return arith("-", Value::integer(0), x);
		}
		case NK::And: {
			if (!toBool(eval(n->kids[0]))) return Value::boolean(false);
			return Value::boolean(toBool(eval(n->kids[1])));
		}
		case NK::Or: {
			if (toBool(eval(n->kids[0]))) return Value::boolean(true);
			return Value::boolean(toBool(eval(n->kids[1])));
		}
		case NK::Coerce: {
			Value v = eval(n->kids[0]);
			Value c = deref(eval(n->kids[1]));
			if (c.type != VT::Class) cantMake(c, "class");
			return coerce(v, FourCC(c.i));
		}
		case NK::Property:
			return evalProperty(n);
		case NK::Element:
			return evalElement(n);
		case NK::Call: case NK::LabeledCall:
			return evalCall(n);
		case NK::Command:
			return evalCommand(n);
		case NK::RefTo:
			return evalRefTo(n);
		case NK::Filter: {
			Value r = evalFilter(n);
			try {
				return deref(r);
			} catch (ScriptError& e) {
				if (!e.hasRange && !e.noRange) {
					e.hasRange = true;
					e.b = n->b;
					e.e = n->e;
				}
				throw;
			}
		}
		case NK::Continue: {
			const NodeP& call = n->kids[0];
			ScriptP owner = frame_->owner;
			Value parent = owner ? owner->parent : Value();
			std::string ln = lower(call->name);
			if (parent.type == VT::Script && !parent.script->isAppleScript) {
				ScriptP hOwner;
				HandlerDefP h = findHandler(parent.script, ln, &hOwner);
				if (h) {
					std::vector<Value> args;
					for (auto& a : call->kids) args.push_back(eval(a));
					return callHandler(h, hOwner, frame_->me, args, call.get());
				}
			}
			failAt(n.get(), -1708, "Can’t continue " + call->name + ".");
		}
		case NK::FileSpec:
			return evalFileSpec(n);
		default:
			break;
	}
	exec(n);
	return std::nullopt;
}

// "x whose test": a reference whose container is x, kept as a reference to the
// specifier when x is one.  The parts of the test that do not refer to "it" are
// evaluated now, as their values become part of the reference.
Value Interpreter::evalFilter(const NodeP& n)
{
	const NodeP& base = n->cont;
	Value cont;
	if ((base->k == NK::Element || base->k == NK::Property) && base->cont) {
		auto ref = std::make_shared<Node>();
		ref->k = NK::RefTo;
		ref->b = base->b;
		ref->e = base->e;
		ref->kids = {base};
		cont = evalRefTo(ref);
	} else {
		cont = eval(base);
	}
	Value r;
	r.type = VT::Reference;
	r.ref = std::make_shared<RefData>();
	r.ref->form = RefForm::Filter;
	if (cont.type == VT::Reference) r.ref->containerRef = cont.ref;
	else r.ref->container = cont;
	r.ref->test = filterTestText(n->kids[0]);
	setCur(n.get());
	return r;
}

static bool refersToIt(const NodeP& n)
{
	if (!n) return false;
	if (n->k == NK::It) return true;
	if (n->k == NK::Its) return true;
	return refersToIt(n->cont);
}

std::string Interpreter::filterTestText(const NodeP& t)
{
	switch (t->k) {
		case NK::And: return filterTestText(t->kids[0]) + " and " + filterTestText(t->kids[1]);
		case NK::Or: return filterTestText(t->kids[0]) + " or " + filterTestText(t->kids[1]);
		case NK::Unary:
			if (t->op == "not") {
				filterTestText(t->kids[0]);
				// QUIRK: a negated test is written back as "not 64" whatever it negates.
				// Evidence: black-box observation through osascript on macOS 10.14.4 and
				// 26.7.3 (tier 2), for "whose not (it = 1)" and "whose it does not
				// contain ...". Test: corpus whose/whose_not, whose/whose_does_not_contain.
				return "not 64";
			}
			break;
		case NK::Binary: {
			const std::string& o = t->op;
			if (o == "notcontains" || o == "notstarts" || o == "notends" || o == "notin") {
				filterTestText(t->kids[0]);
				filterTestText(t->kids[1]);
				return "not 64"; // see the QUIRK above
			}
			std::string l = filterTestText(t->kids[0]), r = filterTestText(t->kids[1]);
			if (o == "in") return r + " contains " + l;
			if (o == "starts") return l + " starts with " + r;
			if (o == "ends") return l + " ends with " + r;
			if (o == "=" || o == "≠" || o == "<" || o == ">" || o == "≤" || o == "≥" || o == "contains")
				return l + " " + o + " " + r;
			break;
		}
		case NK::It: return "it";
		case NK::Property:
			if (t->cont && t->cont->k == NK::It) return t->key.code ? recordLabel(t->key) : t->name;
			break;
		default: break;
	}
	if (refersToIt(t)) {
		// other specifiers of "it" are written without "of it"
		if (t->k == NK::Element && t->cont && t->cont->k == NK::It) {
			Value k1 = t->kids.size() > 0 ? deref(eval(t->kids[0])) : Value();
			Value k2 = t->kids.size() > 1 ? deref(eval(t->kids[1])) : Value();
			return describeSpec(t, k1, k2);
		}
		return "it";
	}
	return sourceForm(deref(eval(t)));
}

Value Interpreter::evalRefTo(const NodeP& n)
{
	const NodeP& x = n->kids[0];
	if (x->k == NK::Filter)
		return evalFilter(x);
	if (x->k == NK::Var) {
		BoxP b = lookupBox(x->name, false);
		if (!b) failAt(x.get(), -2753, "The variable " + x->name + " is not defined.");
		Value r;
		r.type = VT::Reference;
		r.ref = std::make_shared<RefData>();
		r.ref->form = RefForm::Variable;
		r.ref->box = b;
		r.ref->varName = x->name;
		return r;
	}
	if (x->k == NK::Element && x->cont) {
		Value cont = eval(x->cont);
		Value k1 = x->kids.size() > 0 ? eval(x->kids[0]) : Value();
		Value k2 = x->kids.size() > 1 ? eval(x->kids[1]) : Value();
		Value r;
		r.type = VT::Reference;
		r.ref = std::make_shared<RefData>();
		switch (x->form) {
			case ElemForm::Index: r.ref->form = RefForm::Index; break;
			case ElemForm::Range: r.ref->form = RefForm::Range; break;
			case ElemForm::Every: r.ref->form = RefForm::Every; break;
			case ElemForm::Middle: r.ref->form = RefForm::Middle; break;
			case ElemForm::Some: r.ref->form = RefForm::Some; break;
			case ElemForm::Last: r.ref->form = RefForm::Index; k1 = Value::integer(-1); break;
			default: return eval(x);
		}
		r.ref->elemClass = x->code;
		r.ref->elemName = x->name;
		if (cont.type == VT::Reference) r.ref->containerRef = cont.ref;
		else r.ref->container = cont;
		r.ref->key = k1;
		r.ref->key2 = k2;
		return r;
	}
	if (x->k == NK::Property && x->cont) {
		Value cont = eval(x->cont);
		if (cont.type == VT::Script && !x->key.code) {
			BoxP b = findProperty(cont.script, lower(x->key.label), true);
			if (b) {
				Value r;
				r.type = VT::Reference;
				r.ref = std::make_shared<RefData>();
				r.ref->form = RefForm::Variable;
				r.ref->box = b;
				r.ref->varName = x->key.label;
				return r;
			}
		}
		Value r;
		r.type = VT::Reference;
		r.ref = std::make_shared<RefData>();
		r.ref->form = RefForm::Property;
		r.ref->prop = x->key;
		if (cont.type == VT::Reference) r.ref->containerRef = cont.ref;
		else r.ref->container = cont;
		return r;
	}
	return eval(x);
}

Value Interpreter::evalProperty(const NodeP& n)
{
	Value cont;
	bool implicit = !n->cont;
	if (n->cont) cont = eval(n->cont);
	else cont = implicitTarget();
	std::string ln = n->key.code ? n->name : lower(n->key.label);
	if (implicit && (n->key.code == fcc("end ") || n->key.code == fcc("bgng")) && deref(cont).type == VT::Script)
		failAt(n.get(), -1728, "Can’t get " + n->name + ".");
	if (implicit && !n->key.code) {
		// a bare identifier used with "of" never reaches here; implicit user properties
		// resolve as variables
		NodeP v = std::make_shared<Node>(*n);
		v->k = NK::Var;
		return evalVar(v);
	}
	Value r = getProperty(cont, n->key, ln, n.get());
	setCurSpec(n.get());
	return r;
}

Value Interpreter::evalElement(const NodeP& n)
{
	Value cont = n->cont ? eval(n->cont) : implicitTarget();
	Value k1, k2;
	if (n->form == ElemForm::RangeSpec || n->form == ElemForm::Before || n->form == ElemForm::After) {
		// keys are specifiers evaluated against the container later
	} else {
		if (n->kids.size() > 0) k1 = eval(n->kids[0]);
		if (n->kids.size() > 1) k2 = eval(n->kids[1]);
	}
	Value r = getElement(cont, n, k1, k2);
	setCurSpec(n.get());
	return r;
}

Value Interpreter::evalBinary(const NodeP& n)
{
	Value a = eval(n->kids[0]);
	Value b = eval(n->kids[1]);
	const std::string& op = n->op;
	if (op == "=") return Value::boolean(equals(a, b));
	if (op == "≠") return Value::boolean(!equals(a, b));
	if (op == "<") return Value::boolean(compare(a, b, n.get()) < 0);
	if (op == ">") return Value::boolean(compare(a, b, n.get()) > 0);
	if (op == "≤") return Value::boolean(compare(a, b, n.get()) <= 0);
	if (op == "≥") return Value::boolean(compare(a, b, n.get()) >= 0);
	if (op == "contains") return Value::boolean(contains(a, b));
	if (op == "notcontains") return Value::boolean(!contains(a, b));
	if (op == "in") return Value::boolean(contains(b, a));
	if (op == "notin") return Value::boolean(!contains(b, a));
	if (op == "starts") return Value::boolean(startsWith(a, b, false));
	if (op == "notstarts") return Value::boolean(!startsWith(a, b, false));
	if (op == "ends") return Value::boolean(startsWith(a, b, true));
	if (op == "notends") return Value::boolean(!startsWith(a, b, true));
	if (op == "&") return concat(a, b);
	return arith(op, a, b);
}

Value Interpreter::evalFileSpec(const NodeP& n)
{
	Value arg = eval(n->kids[0]);
	if (n->name == "date") {
		Value base;
		double baseSecs = host_->now();
		if (n->cont) {
			base = deref(eval(n->cont));
			if (base.type == VT::Date) baseSecs = *base.d;
		}
		Value t = deref(arg);
		if (t.type == VT::Date) return Value::date(*t.d);
		std::string s = toText(t);
		bool ok = false;
		double secs = parseDate(s, baseSecs, &ok);
		if (!ok) failAt(n.get(), -30720, "Invalid date and time date " + s + ".");
		return Value::date(secs);
	}
	std::string s = toText(arg);
	if (n->name == "application" || n->name == "application id")
		return Value::application(s);
	if (n->name == "posix file") return Value::file(VT::File, s);
	// file / alias specifiers use HFS paths
	std::string posix = "/";
	size_t colon = s.find(':');
	std::string rest = colon == std::string::npos ? "" : s.substr(colon + 1);
	for (char c : rest) posix += c == ':' ? '/' : c;
	if (n->name == "alias")
		failAt(n.get(), -43, "File " + s + " wasn’t found.");
	failAt(n.get(), -1728, "Can’t get file " + sourceForm(Value::text(s)) + ".");
}

} // namespace as
