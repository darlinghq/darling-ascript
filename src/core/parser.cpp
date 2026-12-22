// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Recursive-descent parser.  The grammar follows the AppleScript Language Guide
// (https://developer.apple.com/library/archive/documentation/AppleScript/Conceptual/AppleScriptLangGuide/);
// operator precedence and the diagnostics follow black-box observation of osascript.

#include "parser.h"
#include "text.h"

#include <cmath>
#include <cstring>
#include <set>

namespace as {

static const char* const kReserved[] = {
	"about", "above", "after", "against", "and", "around", "as", "at", "back", "before",
	"beginning", "behind", "below", "beneath", "beside", "between", "but", "by", "considering", "contain",
	"contains", "continue", "copy", "div", "does", "eighth", "else", "end", "equal", "equals", "error",
	"every", "exit", "false", "fifth", "first", "for", "fourth", "from", "front", "get", "given", "global",
	"if", "ignoring", "in", "into", "is", "it", "its", "last", "local", "me", "middle", "mod",
	"my", "ninth", "not", "of", "on", "onto", "or", "over", "prop", "property", "put", "ref",
	"reference", "repeat", "return", "returning", "script", "second", "set", "seventh", "since", "sixth",
	"some", "tell", "tenth", "that", "the", "then", "third", "through", "thru", "timeout", "times", "to",
	"transaction", "true", "try", "until", "where", "while", "whose", "with", "without",
	// terms of the language's own dictionary
	"class", "name", "length", "id", "contents", "rest", "reverse", "count", "number", "text", "string",
	"integer", "real", "list", "record", "boolean", "date", "item", "items", "character", "characters",
	"word", "words", "paragraph", "paragraphs", "version", "parent", "pi", "tab", "linefeed", "space",
	"quote", "yes", "no", "ask", "null", "missing", "result", "seconds", "minutes", "hours", "days", "weeks",
	"year", "month", "day", "weekday", "time", "file", "alias", "handler", "constant", "anything",
	nullptr,
};

bool isReservedWord(const std::string& word)
{
	std::string l;
	for (char c : word) l += char(tolower((unsigned char) c));
	for (int k = 0; kReserved[k]; k++)
		if (l == kReserved[k])
			return true;
	return false;
}

static const struct { const char* name; FourCC code; } kProps[] = {
	{"name", fcc("pnam")}, {"class", fcc("pcls")}, {"length", fcc("leng")}, {"id", fcc("ID  ")},
	{"contents", fcc("pcnt")}, {"rest", fcc("rest")}, {"reverse", fcc("rvse")},
	{"text item delimiters", fcc("txdl")}, {"version", fcc("vers")}, {"parent", fcc("pare")},
	{"year", fcc("year")}, {"month", fcc("mnth")}, {"day", fcc("day ")}, {"weekday", fcc("wkdy")},
	{"hours", fcc("hour")}, {"minutes", fcc("min ")}, {"seconds", fcc("scnd")}, {"time", fcc("time")},
	{"date string", fcc("dstr")}, {"time string", fcc("tstr")}, {"short date string", fcc("shdt")},
	{"quoted form", fcc("strq")}, {"posix path", fcc("psxp")}, {"properties", fcc("pALL")},
	{"days", fcc("days")}, {"weeks", fcc("week")},
	// the fields of the records the Standard Additions dialogs return
	{"button returned", fcc("bhit")}, {"text returned", fcc("ttxt")}, {"gave up", fcc("gavu")},
	{nullptr, 0},
};

FourCC propertyCode(const std::string& lowerName)
{
	for (int k = 0; kProps[k].name; k++)
		if (lowerName == kProps[k].name)
			return kProps[k].code;
	return 0;
}

const char* propertyName(FourCC code)
{
	for (int k = 0; kProps[k].name; k++)
		if (code == kProps[k].code)
			return strcmp(kProps[k].name, "posix path") == 0 ? "POSIX path" : kProps[k].name;
	return nullptr;
}

namespace {

struct ElemClass {
	const char* singular;
	const char* plural;
	FourCC code;
};

const ElemClass kElems[] = {
	{"item", "items", fcc("cobj")},
	{"character", "characters", fcc("cha ")},
	{"word", "words", fcc("cwor")},
	{"paragraph", "paragraphs", fcc("cpar")},
	{"integer", "integers", fcc("long")},
	{"real", "reals", fcc("doub")},
	{"number", "numbers", fcc("nmbr")},
	{"string", "strings", fcc("TEXT")},
	{"list", "lists", fcc("list")},
	{"record", "records", fcc("reco")},
	{"date", "dates", fcc("ldt ")},
	{"text", "texts", fcc("ctxt")},
	{"boolean", "booleans", fcc("bool")},
	{nullptr, nullptr, 0},
};

const char* const kLabels[] = {
	"about", "above", "against", "apart from", "around", "aside from", "at", "below", "beneath", "beside",
	"between", "by", "for", "from", "instead of", "into", "on", "onto", "out of", "over", "since",
	"through", "thru", "under", "to", nullptr,
};

const char* const kOrdinals[] = {"first", "second", "third", "fourth", "fifth", "sixth", "seventh", "eighth", "ninth", "tenth", nullptr};

class Parser {
public:
	explicit Parser(const std::string& src) : src_(src) {}

	ScriptDefP run()
	{
		t_ = tokenize(src_);
		prescan();
		auto sd = std::make_shared<ScriptDef>();
		parseScriptBody(sd, true);
		return sd;
	}

private:
	const std::string& src_;
	std::vector<Token> t_;
	size_t p_ = 0;
	size_t lastEnd_ = 0;
	std::set<std::string> labeledHandlers_;
	int noIn_ = 0;     // "in" is a command label, not a synonym for "of"
	bool noWhoseOnce_ = false; // the next parsePostfix is a container in an "of" chain
	int noLabels_ = 0; // stop expressions at handler-call labels

	// ---- token helpers ----
	const Token& cur() const { return t_[p_]; }
	const Token& at(size_t k) const { return t_[std::min(p_ + k, t_.size() - 1)]; }
	bool w(const char* word, size_t k = 0) const
	{
		const Token& t = at(k);
		return t.kind == Tok::Word && t.lower == word;
	}
	bool op(const char* o, size_t k = 0) const
	{
		const Token& t = at(k);
		return t.kind == Tok::Op && t.text == o;
	}
	bool ph(std::initializer_list<const char*> words) const
	{
		size_t k = 0;
		for (const char* x : words) {
			if (!w(x, k)) return false;
			k++;
		}
		return true;
	}
	bool acceptPh(std::initializer_list<const char*> words)
	{
		if (!ph(words)) return false;
		for (size_t k = 0; k < words.size(); k++) advance();
		return true;
	}
	bool acceptW(const char* word)
	{
		if (!w(word)) return false;
		advance();
		return true;
	}
	bool acceptOp(const char* o)
	{
		if (!op(o)) return false;
		advance();
		return true;
	}
	void advance()
	{
		lastEnd_ = cur().end;
		if (p_ + 1 < t_.size()) p_++;
	}
	bool atEOL() const { return cur().kind == Tok::Newline || cur().kind == Tok::End; }
	bool atEOL(size_t k) const { return at(k).kind == Tok::Newline || at(k).kind == Tok::End; }

	NodeP mk(NK k, size_t b)
	{
		auto n = std::make_shared<Node>();
		n->k = k;
		n->b = b;
		n->e = lastEnd_;
		return n;
	}
	void finish(const NodeP& n) { n->e = lastEnd_; }

	// ---- diagnostics ----
	std::string describe(const Token& t) const
	{
		switch (t.kind) {
			case Tok::End: return "end of script";
			case Tok::Newline:
				if (t.text == "--") return "“--”";
				if (t.text == "(*") return "“(*”";
				return "end of line";
			case Tok::Integer: case Tok::Real: return "number";
			case Tok::String: return "“\"”";
			case Tok::Word:
				if (t.lower != "text" && elemSingularWord(t.lower)) return "class name";
				return isReservedWord(t.text) ? "“" + t.lower + "”" : "identifier";
			case Tok::Piped: return "identifier";
			case Tok::Op: return "“" + t.text + "”";
			case Tok::Chevron: return "«" + t.text + "»";
			case Tok::Possessive: return "“'s”";
		}
		return "unknown token";
	}
	[[noreturn]] void expected(const std::string& what)
	{
		const Token& t = cur();
		throw SyntaxError{"Expected " + what + " but found " + describe(t) + ".", t.begin, t.kind == Tok::End ? t.begin : t.end};
	}
	[[noreturn]] void cantGoAfter(size_t prevIndex)
	{
		const Token& prev = t_[prevIndex];
		const Token& t = cur();
		std::string what = describe(t);
		std::string article = "A ";
		throw SyntaxError{article + what + " can’t go after this " + describe(prev) + ".", prev.begin, t.end};
	}

	// ---- prescan for labeled handler names ----
	void prescan()
	{
		bool lineStart = true;
		for (size_t i = 0; i + 1 < t_.size(); i++) {
			const Token& t = t_[i];
			if (t.kind == Tok::Newline) { lineStart = true; continue; }
			if (lineStart && t.kind == Tok::Word && (t.lower == "on" || t.lower == "to")) {
				const Token& n = t_[i + 1];
				if ((n.kind == Tok::Word || n.kind == Tok::Piped) && n.lower != "error" && n.lower != "run") {
					const Token& after = t_[std::min(i + 2, t_.size() - 1)];
					if (!(after.kind == Tok::Op && after.text == "("))
						labeledHandlers_.insert(n.lower);
				}
			}
			lineStart = false;
		}
	}

	bool isLabelAt(size_t k, size_t* len) const
	{
		for (int i = 0; kLabels[i]; i++) {
			std::string l = kLabels[i];
			size_t sp = l.find(' ');
			if (sp == std::string::npos) {
				if (w(kLabels[i], k)) { *len = 1; return true; }
			} else {
				if (w(l.substr(0, sp).c_str(), k) && w(l.substr(sp + 1).c_str(), k + 1)) { *len = 2; return true; }
			}
		}
		return false;
	}

	// ---- statements ----
	void skipNewlines()
	{
		while (cur().kind == Tok::Newline) {
			if (cur().blockOpen) {
				size_t idx = p_;
				advance();
				if (!atEOL()) {
					const Token& c = t_[idx];
					const Token& t = cur();
					throw SyntaxError{"A " + describe(t) + " can’t go after this “*)”.", c.end - 2, t.end};
				}
				continue;
			}
			advance();
		}
	}

	void endStatement()
	{
		if (cur().kind == Tok::End) return;
		if (cur().kind == Tok::Newline) {
			if (cur().blockOpen) {
				size_t idx = p_;
				advance();
				if (!atEOL()) {
					const Token& c = t_[idx];
					const Token& t = cur();
					throw SyntaxError{"A " + describe(t) + " can’t go after this “*)”.", c.end - 2, t.end};
				}
			}
			skipNewlines();
			return;
		}
		cantGoAfter(p_ - 1);
	}

	void parseScriptBody(const ScriptDefP& sd, bool topLevel)
	{
		auto body = std::make_shared<Node>();
		body->k = NK::Block;
		sd->runBody = body;
		size_t firstStatement = SIZE_MAX;
		for (;;) {
			skipNewlines();
			if (cur().kind == Tok::End) {
				if (!topLevel) expected("end of line");
				break;
			}
			if (firstStatement == SIZE_MAX) firstStatement = p_;
			bool sawStatement = p_ != firstStatement;
			if (!topLevel && w("end")) break;
			if (w("end") && !atEOL(1)) {
				// A stray "end": on the first line the word after it is reported, later
				// "end" is taken as an expression of its own (see below).
				size_t idx = p_;
				advance();
				if (!sawStatement && w("tell")) {
					// "end tell" is one term of its own
					throw SyntaxError{"A “end tell” can’t go here.", t_[idx].begin, cur().end, -2740};
				}
				if (!sawStatement) cantGoAfter(idx);
				expected("end of line, etc.");
			}
			if (w("on") || w("to")) {
				size_t b = cur().begin;
				HandlerDefP h = parseHandler();
				if (h->lname == "run") {
					if (sd->hasExplicitRun)
						throw SyntaxError{"The run handler is specified more than once, or there were top-level commands in addition to the run handler.", 0, 0, -2752, true};
					sd->hasExplicitRun = true;
				}
				if (sd->handlers.count(h->lname))
					throw SyntaxError{"The " + h->name + " handler is specified more than once.", b, lastEnd_, -2752};
				sd->handlers[h->lname] = h;
				sd->lastKind = ScriptDef::Last::Handler;
				sd->lastName = h->name;
				endStatement();
				continue;
			}
			if (w("property") || w("prop")) {
				advance();
				std::string name = parseIdentifier("property name");
				if (!acceptOp(":")) expected("“:”");
				NodeP init = parseExpr();
				sd->properties.push_back({name, init});
				sd->order.push_back(name);
				sd->lastKind = ScriptDef::Last::Property;
				sd->lastName = name;
				endStatement();
				continue;
			}
			if (w("script")) {
				advance();
				std::string name = atEOL() ? "" : parseIdentifier("script name");
				auto child = std::make_shared<ScriptDef>();
				child->name = name;
				if (!atEOL()) expected("end of line");
				parseScriptBody(child, false);
				expectEnd("script");
				sd->scripts.push_back({name, child});
				sd->order.push_back(name);
				sd->lastKind = ScriptDef::Last::Script;
				sd->lastName = name;
				endStatement();
				continue;
			}
			NodeP s = parseStatement();
			body->kids.push_back(s);
			if (s->k != NK::Nop) sd->lastKind = ScriptDef::Last::Statement;
			endStatement();
		}
		if (sd->hasExplicitRun) {
			for (auto& k : body->kids)
				if (k->k != NK::Global && k->k != NK::Local && k->k != NK::Nop)
					throw SyntaxError{"The run handler is specified more than once, or there were top-level commands in addition to the run handler.", 0, 0, -2752, true};
		}
	}

	void expectEnd(const char* what)
	{
		if (!acceptW("end")) expected("“end”");
		if (atEOL()) return;
		if (what && w(what)) { advance(); if (strcmp(what, "using") == 0) { acceptW("terms"); acceptW("from"); } return; }
		if (!what && (cur().kind == Tok::Word || cur().kind == Tok::Piped)) { advance(); return; }
		if (what) {
			std::string msg = "Expected “end” or “end ";
			msg += what;
			msg += "”";
			expected(msg);
		}
	}

	std::string parseIdentifier(const char* what)
	{
		const Token& t = cur();
		if (t.kind == Tok::Piped || (t.kind == Tok::Word && !isReservedWord(t.text))) {
			std::string n = t.text;
			advance();
			return n;
		}
		// some terms may still be used as names (properties, handlers)
		if (t.kind == Tok::Word && !w("end") && !w("on") && !w("to") && !w("of") && !w("if") && !w("repeat")
				&& !w("set") && !w("tell") && !w("try") && !w("return") && !w("script") && !w("given")
				&& !w("with") && !w("without") && !w("in") && !w("and") && !w("or") && !w("not")) {
			std::string n = t.text;
			advance();
			return n;
		}
		expected(what);
	}

	NodeP parseParamPattern()
	{
		size_t b = cur().begin;
		if (op("{")) {
			NodeP n = parseListOrRecord();
			return n;
		}
		std::string name = parseIdentifier("identifier");
		NodeP v = mk(NK::Var, b);
		v->name = name;
		return v;
	}

	HandlerDefP parseHandler()
	{
		size_t b = cur().begin;
		advance(); // on / to
		auto h = std::make_shared<HandlerDef>();
		h->b = b;
		const Token& nt = cur();
		// a handler of an event written with its codes, «event xxxxyyyy»
		bool event = nt.kind == Tok::Chevron && nt.text.compare(0, 6, "event ") == 0;
		if (!event && nt.kind != Tok::Word && nt.kind != Tok::Piped) expected("identifier");
		h->name = event ? "«" + nt.text + "»" : nt.text;
		h->lname = event ? eventHandlerKey(nt.text.substr(6)) : nt.lower;
		advance();
		if (acceptOp("(")) {
			if (!acceptOp(")")) {
				for (;;) {
					h->params.push_back(parseParamPattern());
					if (acceptOp(")")) break;
					if (!acceptOp(",")) expected("“,” or “)”");
				}
			}
		} else if (h->lname == "run" || h->lname == "open" || h->lname == "quit" || h->lname == "idle"
				|| h->lname == "reopen") {
			if (!atEOL()) h->params.push_back(parseParamPattern());
		} else {
			h->labeled = true;
			bool any = false;
			if (w("of") || w("in")) {
				advance();
				h->direct = parseParamPattern();
			} else if (event && !atEOL() && !w("given")) {
				h->direct = parseParamPattern();
				any = true;
			}
			for (;;) {
				size_t len;
				if (isLabelAt(0, &len)) {
					std::string label = cur().lower;
					if (len == 2) label += " " + at(1).lower;
					if (label == "through") label = "thru";
					for (size_t k = 0; k < len; k++) advance();
					h->labelParams.push_back({label, parseParamPattern()});
					any = true;
					continue;
				}
				break;
			}
			if (acceptW("given")) {
				for (;;) {
					std::string label;
					if (cur().kind == Tok::Chevron) {
						label = "«" + cur().text + "»";
						advance();
					} else {
						label = parseIdentifier("parameter name");
					}
					if (!acceptOp(":")) expected("“:”");
					h->givenParams.push_back({label, parseParamPattern()});
					any = true;
					if (!acceptOp(",")) break;
				}
			}
			if (!any && !atEOL() && h->direct)
				expected("“given”, “in”, “of”, expression, “with”, “without”, other parameter name, etc.");
			if (!any && !atEOL())
				expected("“given”, “into”, “with”, “without” or other parameter name");
			if (!any && h->direct)
				expected("“given”, “into”, “with”, “without” or other parameter name");
		}
		if (!atEOL()) expected("end of line");
		h->body = parseBlock();
		if (!acceptW("end")) expected("“end”");
		if (!atEOL()) {
			if (cur().kind == Tok::Word || cur().kind == Tok::Piped || cur().kind == Tok::Chevron) {
				if (cur().kind == Tok::Chevron ? eventHandlerKey(cur().text.size() > 6 ? cur().text.substr(6) : "") != h->lname : cur().lower != h->lname)
					expected("“end” or “end " + h->name + "”");
				advance();
			}
		}
		h->e = lastEnd_;
		return h;
	}

	bool atBlockEnd() const
	{
		return cur().kind == Tok::End || w("end") || w("else") || (w("on") && w("error", 1));
	}

	NodeP parseBlock()
	{
		auto blk = std::make_shared<Node>();
		blk->k = NK::Block;
		blk->b = cur().begin;
		skipNewlines();
		while (!atBlockEnd()) {
			if (w("on") || w("to")) expected("“end”");
			if (w("property") || w("prop")) expected("“end”");
			if (w("script")) {
				size_t b = cur().begin;
				advance();
				std::string name = atEOL() ? "" : parseIdentifier("script name");
				auto child = std::make_shared<ScriptDef>();
				child->name = name;
				parseScriptBody(child, false);
				expectEnd("script");
				NodeP s = mk(NK::ScriptStmt, b);
				s->script = child;
				s->name = name;
				blk->kids.push_back(s);
				endStatement();
				continue;
			}
			blk->kids.push_back(parseStatement());
			endStatement();
		}
		blk->e = lastEnd_;
		return blk;
	}

	NodeP parseStatement()
	{
		size_t b = cur().begin;
		if (acceptW("set")) {
			NodeP target = parseExpr();
			if (!acceptW("to")) expected("“to”");
			NodeP value = parseExpr();
			NodeP n = mk(NK::Set, b);
			checkAssignable(target, n);
			n->kids = {target, value};
			return n;
		}
		if (acceptW("copy")) {
			NodeP value = parseExpr();
			if (!acceptW("to")) expected("“to”");
			NodeP target = parseExpr();
			NodeP n = mk(NK::Copy, b);
			checkAssignable(target, n);
			n->kids = {value, target};
			return n;
		}
		if (acceptW("get")) {
			NodeP v = parseExpr();
			NodeP n = mk(NK::ExprStmt, b);
			n->kids = {v};
			return n;
		}
		if (acceptW("return")) {
			NodeP n = mk(NK::Return, b);
			if (!atEOL() && !w("else") && !w("end"))
				n->kids.push_back(parseExpr());
			finish(n);
			return n;
		}
		if (w("if")) return parseIf();
		if (w("repeat")) return parseRepeat();
		if (acceptW("exit")) {
			acceptW("repeat");
			return mk(NK::Exit, b);
		}
		if (w("try")) return parseTry();
		if (w("error")) return parseError();
		if (acceptW("tell")) {
			NodeP target = parseExpr();
			NodeP n = mk(NK::Tell, b);
			if (acceptW("to")) {
				NodeP s = parseStatement();
				auto blk = std::make_shared<Node>();
				blk->k = NK::Block;
				blk->kids.push_back(s);
				n->kids = {target, blk};
			} else {
				if (!atEOL()) expected("end of line, etc.");
				NodeP body = parseBlock();
				expectEnd("tell");
				n->kids = {target, body};
			}
			finish(n);
			return n;
		}
		if (w("considering") || w("ignoring")) return parseConsidering();
		if (ph({"using", "terms", "from"})) {
			advance(); advance(); advance();
			while (!atEOL()) advance();
			NodeP body = parseBlock();
			expectEnd("using");
			return body;
		}
		if (ph({"with", "timeout"})) {
			advance(); advance();
			acceptW("of");
			parseExpr();
			acceptW("seconds") || acceptW("second");
			NodeP body = parseBlock();
			expectEnd("timeout");
			return body;
		}
		if (ph({"with", "transaction"})) {
			advance(); advance();
			if (!atEOL()) parseExpr();
			NodeP body = parseBlock();
			expectEnd("transaction");
			return body;
		}
		if (w("global") || w("local")) {
			bool global = w("global");
			advance();
			NodeP n = mk(global ? NK::Global : NK::Local, b);
			for (;;) {
				n->names.push_back(parseIdentifier("identifier"));
				if (!acceptOp(",")) break;
			}
			finish(n);
			return n;
		}
		NodeP e = parseExpr();
		NodeP n = mk(NK::ExprStmt, b);
		n->kids = {e};
		return n;
	}

	void checkAssignable(const NodeP& target, const NodeP& stmt)
	{
		switch (target->k) {
			case NK::Var: case NK::Property: case NK::Element: case NK::ListLit: case NK::RecordLit:
			case NK::My: case NK::Its: case NK::Result:
				return;
			default:
				break;
		}
		std::string tsrc = src_.substr(target->b, target->e - target->b);
		throw SyntaxError{"Can’t set " + tsrc + " to " + "%VALUE%" + ". Access not allowed.", stmt->b, 0, -10003};
	}

	NodeP parseIf()
	{
		size_t b = cur().begin;
		advance();
		NodeP n = mk(NK::If, b);
		NodeP cond = parseExpr();
		bool then = acceptW("then");
		if (then && !atEOL()) {
			// single-line form
			NodeP s = parseStatement();
			auto blk = std::make_shared<Node>();
			blk->k = NK::Block;
			blk->kids.push_back(s);
			n->kids = {cond, blk};
			finish(n);
			return n;
		}
		if (!atEOL()) expected("“then”");
		n->kids.push_back(cond);
		n->kids.push_back(parseBlock());
		for (;;) {
			if (w("else")) {
				advance();
				if (acceptW("if")) {
					n->kids.push_back(parseExpr());
					acceptW("then");
					if (!atEOL()) expected("end of line");
					n->kids.push_back(parseBlock());
					continue;
				}
				if (!atEOL()) expected("end of line");
				n->kids.push_back(parseBlock());
				if (w("else")) expected("“end”");
			}
			break;
		}
		if (cur().kind == Tok::End) expected("“else”, etc.");
		expectEnd("if");
		finish(n);
		return n;
	}

	NodeP parseRepeat()
	{
		size_t b = cur().begin;
		advance();
		NodeP n;
		if (atEOL()) {
			n = mk(NK::RepeatForever, b);
		} else if (acceptW("while")) {
			n = mk(NK::RepeatWhile, b);
			n->kids.push_back(parseExpr());
		} else if (acceptW("until")) {
			n = mk(NK::RepeatUntil, b);
			n->kids.push_back(parseExpr());
		} else if (acceptW("with")) {
			std::string var = parseIdentifier("variable name");
			if (acceptW("from")) {
				n = mk(NK::RepeatWith, b);
				n->name = var;
				n->kids.push_back(parseExpr());
				if (!acceptW("to")) expected("“to”");
				n->kids.push_back(parseExpr());
				if (acceptW("by")) n->kids.push_back(parseExpr());
				else n->kids.push_back(nullptr);
			} else if (acceptW("in")) {
				n = mk(NK::RepeatIn, b);
				n->name = var;
				n->kids.push_back(parseExpr());
			} else {
				expected("“from” or “in”");
			}
		} else {
			n = mk(NK::RepeatTimes, b);
			n->kids.push_back(parseExpr());
			acceptW("times");
		}
		if (!atEOL()) expected("end of line");
		n->kids.push_back(parseBlock());
		expectEnd("repeat");
		finish(n);
		return n;
	}

	NodeP parseTry()
	{
		size_t b = cur().begin;
		advance();
		NodeP n = mk(NK::Try, b);
		n->kids.push_back(parseBlock());
		if (w("on") && w("error", 1)) {
			advance(); advance();
			auto var = [&](const char* label) {
				std::string name = parseIdentifier("identifier");
				n->labels.push_back({label, nullptr});
				n->names.push_back(name);
			};
			if (!atEOL() && !w("number") && !w("from") && !w("partial") && !w("to"))
				var("message");
			for (;;) {
				if (acceptW("number")) { var("number"); continue; }
				if (acceptW("from")) { var("from"); continue; }
				if (acceptPh({"partial", "result"})) { var("partial"); continue; }
				if (acceptW("to")) { var("to"); continue; }
				break;
			}
			if (!atEOL()) expected("end of line");
			n->kids.push_back(parseBlock());
		}
		if (!acceptW("end")) expected("“end”");
		if (!atEOL() && (w("try") || w("error"))) advance();
		finish(n);
		return n;
	}

	NodeP parseError()
	{
		size_t b = cur().begin;
		advance();
		NodeP n = mk(NK::Error, b);
		if (!atEOL() && !w("number") && !w("from") && !w("partial") && !w("to") && !w("end") && !w("else"))
			n->labels.push_back({"message", parseExpr()});
		for (;;) {
			if (acceptW("number")) { n->labels.push_back({"number", parseExpr()}); continue; }
			if (acceptW("from")) { n->labels.push_back({"from", parseExpr()}); continue; }
			if (acceptPh({"partial", "result"})) { n->labels.push_back({"partial", parseExpr()}); continue; }
			if (acceptW("to")) { n->labels.push_back({"to", parseExpr()}); continue; }
			break;
		}
		finish(n);
		return n;
	}

	unsigned parseAttribute()
	{
		if (acceptW("case")) return kConsiderCase;
		if (acceptW("diacriticals")) return kConsiderDiacriticals;
		if (acceptPh({"white", "space"})) return kConsiderWhiteSpace;
		if (acceptW("hyphens")) return kConsiderHyphens;
		if (acceptW("punctuation")) return kConsiderPunctuation;
		if (acceptPh({"numeric", "strings"})) return kConsiderNumericStrings;
		if (acceptW("expansion")) return 0;
		if (acceptPh({"application", "responses"})) return 0;
		expected("“application responses”, “case”, “diacriticals”, “expansion”, “hyphens”, “numeric strings”, “punctuation” or “white space”");
	}

	NodeP parseConsidering()
	{
		size_t b = cur().begin;
		bool considering = w("considering");
		advance();
		NodeP n = mk(NK::Considering, b);
		bool mode = considering;
		for (;;) {
			unsigned a = parseAttribute();
			if (mode) n->flagsOn |= a; else n->flagsOff |= a;
			if (acceptOp(",") || acceptW("and")) continue;
			if (acceptW("but")) {
				if (acceptW("ignoring")) mode = false;
				else if (acceptW("considering")) mode = true;
				else expected("“considering” or “ignoring”");
				continue;
			}
			break;
		}
		if (!atEOL()) expected("end of line");
		n->kids.push_back(parseBlock());
		expectEnd(considering ? "considering" : "ignoring");
		finish(n);
		return n;
	}

	// ---- expressions ----
public:
	NodeP parseExpr() { return parseOr(); }

private:
	NodeP binary(const std::string& o, NodeP a, NodeP b2, size_t b)
	{
		NodeP n = mk(NK::Binary, b);
		n->op = o;
		n->kids = {a, b2};
		return fold(n);
	}

	NodeP parseOr()
	{
		size_t b = cur().begin;
		NodeP l = parseAnd();
		while (w("or")) {
			advance();
			NodeP r = parseAnd();
			NodeP n = mk(NK::Or, b);
			n->kids = {l, r};
			l = n;
		}
		return l;
	}

	NodeP parseAnd()
	{
		size_t b = cur().begin;
		NodeP l = parseNot();
		while (w("and")) {
			advance();
			NodeP r = parseNot();
			NodeP n = mk(NK::And, b);
			n->kids = {l, r};
			l = n;
		}
		return l;
	}

	NodeP parseNot()
	{
		size_t b = cur().begin;
		if (acceptW("not")) {
			NodeP x = parseNot();
			NodeP n = mk(NK::Unary, b);
			n->op = "not";
			n->kids = {x};
			return n;
		}
		return parseEquality();
	}

	// Comparison operators, longest phrase first.  Returns the canonical operator.
	std::string matchComparison(bool equalityLevel)
	{
		struct P { std::initializer_list<const char*> words; const char* op; bool eq; };
		static const P phrases[] = {
			{{"is", "not", "greater", "than", "or", "equal", "to"}, "<", false},
			{{"isn't", "greater", "than", "or", "equal", "to"}, "<", false},
			{{"is", "not", "less", "than", "or", "equal", "to"}, ">", false},
			{{"isn't", "less", "than", "or", "equal", "to"}, ">", false},
			{{"is", "greater", "than", "or", "equal", "to"}, "≥", false},
			{{"is", "less", "than", "or", "equal", "to"}, "≤", false},
			{{"greater", "than", "or", "equal", "to"}, "≥", false},
			{{"less", "than", "or", "equal", "to"}, "≤", false},
			{{"is", "greater", "than", "or", "equal"}, "≥", false},
			{{"is", "less", "than", "or", "equal"}, "≤", false},
			{{"is", "not", "equal", "to"}, "≠", true},
			{{"isn't", "equal", "to"}, "≠", true},
			{{"is", "not", "greater", "than"}, "≤", false},
			{{"isn't", "greater", "than"}, "≤", false},
			{{"is", "not", "less", "than"}, "≥", false},
			{{"isn't", "less", "than"}, "≥", false},
			{{"is", "not", "contained", "by"}, "notin", false},
			{{"isn't", "contained", "by"}, "notin", false},
			{{"does", "not", "come", "before"}, "≥", false},
			{{"doesn't", "come", "before"}, "≥", false},
			{{"does", "not", "come", "after"}, "≤", false},
			{{"doesn't", "come", "after"}, "≤", false},
			{{"does", "not", "contain"}, "notcontains", false},
			{{"doesn't", "contain"}, "notcontains", false},
			{{"does", "not", "start", "with"}, "notstarts", false},
			{{"doesn't", "start", "with"}, "notstarts", false},
			{{"does", "not", "begin", "with"}, "notstarts", false},
			{{"doesn't", "begin", "with"}, "notstarts", false},
			{{"does", "not", "end", "with"}, "notends", false},
			{{"doesn't", "end", "with"}, "notends", false},
			{{"does", "not", "equal"}, "≠", true},
			{{"doesn't", "equal"}, "≠", true},
			{{"is", "equal", "to"}, "=", true},
			{{"is", "greater", "than"}, ">", false},
			{{"is", "less", "than"}, "<", false},
			{{"is", "contained", "by"}, "in", false},
			{{"is", "not", "in"}, "notin", false},
			{{"isn't", "in"}, "notin", false},
			{{"greater", "than"}, ">", false},
			{{"less", "than"}, "<", false},
			{{"comes", "before"}, "<", false},
			{{"comes", "after"}, ">", false},
			{{"is", "equal"}, "=", true},
			{{"is", "not"}, "≠", true},
			{{"is", "in"}, "in", false},
			{{"starts", "with"}, "starts", false},
			{{"start", "with"}, "starts", false},
			{{"begins", "with"}, "starts", false},
			{{"begin", "with"}, "starts", false},
			{{"ends", "with"}, "ends", false},
			{{"equal", "to"}, "=", true},
			{{"isn't"}, "≠", true},
			{{"is"}, "=", true},
			{{"equals"}, "=", true},
			{{"contains"}, "contains", false},
			{{"contain"}, "contains", false},
		};
		for (const P& x : phrases) {
			if (x.eq != equalityLevel) continue;
			if (ph(x.words)) {
				// "ends with" must not swallow "end" closing a block
				for (size_t k = 0; k < x.words.size(); k++) advance();
				return x.op;
			}
		}
		if (equalityLevel) {
			if (op("=")) { advance(); return "="; }
			if (op("≠")) { advance(); return "≠"; }
		} else {
			if (op("<")) { advance(); return "<"; }
			if (op(">")) { advance(); return ">"; }
			if (op("≤")) { advance(); return "≤"; }
			if (op("≥")) { advance(); return "≥"; }
		}
		return "";
	}

	NodeP parseEquality()
	{
		size_t b = cur().begin;
		NodeP l = parseRelational();
		for (;;) {
			std::string o = matchComparison(true);
			if (o.empty()) break;
			NodeP r = parseRelational();
			l = binary(o, l, r, b);
		}
		return l;
	}

	NodeP parseRelational()
	{
		size_t b = cur().begin;
		NodeP l = parseAs();
		for (;;) {
			std::string o = matchComparison(false);
			if (o.empty()) break;
			NodeP r = parseAs();
			l = binary(o, l, r, b);
		}
		return l;
	}

	NodeP parseAs()
	{
		size_t b = cur().begin;
		NodeP l = parseConcat();
		while (w("as")) {
			advance();
			NodeP cls = parseClassName();
			NodeP n = mk(NK::Coerce, b);
			n->kids = {l, cls};
			l = n;
		}
		return l;
	}

	NodeP parseClassName()
	{
		size_t b = cur().begin;
		if (cur().kind == Tok::Chevron) return parsePrimary();
		if (cur().kind == Tok::Word) {
			static const char* const two[][2] = {{"unicode", "text"}, {"posix", "file"}, {"text", "item"}, {"missing", "value"}, {"styled", "text"}, {nullptr, nullptr}};
			for (int k = 0; two[k][0]; k++) {
				if (ph({two[k][0], two[k][1]})) {
					advance(); advance();
					NodeP n = mk(NK::Literal, b);
					std::string nm = std::string(two[k][0]) + " " + two[k][1];
					if (nm == "posix file") n->lit = Value::cls(fcc("furl"));
					else if (nm == "styled text") n->lit = Value::cls(fcc("TEXT"));
					else n->lit = Value::cls(termByName(nm)->code);
					return n;
				}
			}
			const Term* t = termByName(cur().lower);
			if (t && t->isClass) {
				advance();
				NodeP n = mk(NK::Literal, b);
				n->lit = Value::cls(t->code);
				return n;
			}
			if (w("each") || w("every")) expected("class name");
			// a variable holding a class
			if (!isReservedWord(cur().text)) expected("class name");
		}
		if (cur().kind == Tok::Piped || op("(")) return parseUnary();
		expected("class name");
	}

	NodeP parseConcat()
	{
		size_t b = cur().begin;
		NodeP l = parseAdditive();
		while (op("&")) {
			advance();
			NodeP r = parseAdditive();
			l = binary("&", l, r, b);
		}
		return l;
	}

	NodeP parseAdditive()
	{
		size_t b = cur().begin;
		NodeP l = parseMultiplicative();
		while (op("+") || op("-")) {
			std::string o = cur().text;
			advance();
			NodeP r = parseMultiplicative();
			l = binary(o, l, r, b);
		}
		return l;
	}

	NodeP parseMultiplicative()
	{
		size_t b = cur().begin;
		NodeP l = parsePower();
		for (;;) {
			std::string o;
			if (op("*")) o = "*";
			else if (op("/") || op("÷")) o = "/";
			else if (w("div")) o = "div";
			else if (w("mod")) o = "mod";
			else break;
			advance();
			NodeP r = parsePower();
			l = binary(o, l, r, b);
		}
		return l;
	}

	NodeP parsePower()
	{
		size_t b = cur().begin;
		NodeP l = parseUnary();
		if (op("^")) {
			advance();
			NodeP r = parsePower();
			l = binary("^", l, r, b);
		}
		return l;
	}

	NodeP parseUnary()
	{
		size_t b = cur().begin;
		if (op("-") || op("+")) {
			std::string o = cur().text;
			advance();
			NodeP x = parseUnary();
			NodeP n = mk(NK::Unary, b);
			n->op = o;
			n->kids = {x};
			return fold(n);
		}
		if (ph({"a", "reference", "to"}) || w("ref") || ph({"reference", "to"})) {
			if (w("a")) advance();
			if (w("reference")) { advance(); advance(); } else advance();
			NodeP x = parseUnary();
			NodeP n = mk(NK::RefTo, b);
			n->kids = {x};
			return n;
		}
		return parsePostfix(parsePrimary());
	}

	// primary followed by possessives and "of" on calls
	NodeP parsePostfix(NodeP n)
	{
		bool allowWhose = !noWhoseOnce_;
		noWhoseOnce_ = false;
		for (;;) {
			size_t b = n->b;
			if (cur().kind == Tok::Possessive) {
				advance();
				NodeP rhs = parsePrimary(true);
				if (rhs->k == NK::Var) {
					NodeP pn = mk(NK::Property, rhs->b);
					pn->name = rhs->name;
					pn->key.label = rhs->name;
					pn->specEnd = rhs->e;
					rhs = pn;
				}
				attachContainer(rhs, n);
				rhs->b = b;
				finish(rhs);
				n = rhs;
				continue;
			}
			if ((n->k == NK::Call || n->k == NK::LabeledCall) && !n->cont && (w("of") || (w("in") && !noIn_))) {
				advance();
				n->cont = parseContainer();
				continue;
			}
			// A filter applies to the whole specifier with its "of" chain, so it is only
			// taken here and not by the containers inside the chain.
			if (allowWhose && (w("whose") || w("where"))) {
				advance();
				NodeP test = parseOr();
				NodeP f = mk(NK::Filter, b);
				f->cont = n;
				f->kids = {test};
				finish(f);
				n = f;
				continue;
			}
			break;
		}
		return n;
	}

	// The container after "of": a primary with its own "of" chain, no binary operators.
	NodeP parseContainer()
	{
		size_t b = cur().begin;
		if (op("-")) {
			advance();
			NodeP x = parseContainer();
			NodeP n = mk(NK::Unary, b);
			n->op = "-";
			n->kids = {x};
			return fold(n);
		}
		NodeP p = parsePrimary();
		noWhoseOnce_ = true;
		return parsePostfix(p);
	}

	void attachContainer(const NodeP& n, const NodeP& cont)
	{
		// find the innermost node without a container ("item 1 of item 2" chains)
		NodeP x = n;
		while (x->cont && (x->cont->k == NK::Property || x->cont->k == NK::Element))
			x = x->cont;
		if (!x->cont) x->cont = cont;
		else {
			NodeP inner = x->cont;
			x->cont = cont; // should not happen
			(void) inner;
		}
	}

	bool maybeOf(const NodeP& n)
	{
		n->specEnd = lastEnd_;
		if (w("of") || (w("in") && !noIn_)) {
			advance();
			n->cont = parseContainer();
			finish(n);
			return true;
		}
		return false;
	}

	static bool elemSingularWord(const std::string& lower)
	{
		for (const ElemClass* e = kElems; e->singular; e++)
			if (lower == e->singular) return true;
		return false;
	}
	const ElemClass* elemSingular(size_t k = 0) const
	{
		const Token& t = at(k);
		if (t.kind != Tok::Word) return nullptr;
		for (const ElemClass* e = kElems; e->singular; e++)
			if (t.lower == e->singular) return e;
		return nullptr;
	}
	const ElemClass* elemPlural(size_t k = 0) const
	{
		const Token& t = at(k);
		if (t.kind != Tok::Word) return nullptr;
		for (const ElemClass* e = kElems; e->singular; e++)
			if (t.lower == e->plural) return e;
		return nullptr;
	}

	// Can the current token begin an index expression?
	bool startsIndex() const
	{
		const Token& t = cur();
		switch (t.kind) {
			case Tok::Integer: case Tok::Real: case Tok::String: case Tok::Piped: return true;
			case Tok::Op: return t.text == "(" || t.text == "-" || t.text == "{";
			case Tok::Word:
				if (isReservedWord(t.text))
					return t.lower == "pi" || t.lower == "my" || t.lower == "its" || t.lower == "count" || t.lower == "length"
						|| t.lower == "number" || t.lower == "result";
				return true;
			default: return false;
		}
	}

	NodeP parseIndexExpr()
	{
		size_t b = cur().begin;
		if (op("-") || op("+")) {
			std::string o = cur().text;
			advance();
			NodeP x = parseIndexExpr();
			NodeP n = mk(NK::Unary, b);
			n->op = o;
			n->kids = {x};
			return fold(n);
		}
		NodeP x = parsePrimary(false, true);
		return x;
	}

	NodeP element(size_t b, const ElemClass* e, ElemForm f, const std::string& elemName)
	{
		NodeP n = mk(NK::Element, b);
		n->code = e ? e->code : fcc("citm");
		n->name = e ? e->singular : elemName;
		if (!elemName.empty()) n->name = elemName;
		n->form = f;
		return n;
	}

	// element class word(s) at the cursor: "item", "text item", ...; consumes them.
	bool parseElemClassWord(bool plural, const ElemClass** ec, std::string* name)
	{
		if (plural ? ph({"text", "items"}) : ph({"text", "item"})) {
			advance(); advance();
			*ec = nullptr;
			*name = "text item";
			return true;
		}
		const ElemClass* e = plural ? elemPlural() : elemSingular();
		if (!e) return false;
		advance();
		*ec = e;
		*name = e->singular;
		return true;
	}

	NodeP parsePrimary(bool afterPossessive = false, bool indexContext = false)
	{
		const Token& t = cur();
		size_t b = t.begin;
		switch (t.kind) {
			case Tok::Integer: {
				advance();
				NodeP n = mk(NK::Literal, b);
				n->lit = (t.integer > kMaxInt) ? Value::real(t.real) : Value::integer(t.integer);
				return n;
			}
			case Tok::Real: {
				advance();
				NodeP n = mk(NK::Literal, b);
				n->lit = Value::real(t.real);
				return n;
			}
			case Tok::String: {
				advance();
				NodeP n = mk(NK::Literal, b);
				n->lit = Value::text(t.text);
				return n;
			}
			case Tok::Chevron: return parseChevron();
			case Tok::Piped: return parseIdentifierPrimary(indexContext);
			case Tok::Op:
				if (t.text == "(") {
					advance();
					int saveIn = noIn_, saveLabels = noLabels_;
					noIn_ = 0; noLabels_ = 0;
					skipNewlines();
					NodeP x;
					size_t first = p_;
					try {
						x = parseExpr();
					} catch (SyntaxError& e) {
						const std::string pre = "Expected expression but found";
						if (e.message.compare(0, pre.size(), pre) == 0 && e.begin == t_[first].begin)
							e.message = "Expected expression, “)”, etc. but found" + e.message.substr(pre.size());
						throw;
					}
					noIn_ = saveIn; noLabels_ = saveLabels;
					if (!acceptOp(")")) expected("“,”");
					x->b = b;
					x->e = lastEnd_;
					return x;
				}
				if (t.text == "{") return parseListOrRecord();
				expected("expression");
			case Tok::Word: break;
			default: expected("expression");
		}
		const std::string& l = t.lower;

		if (l == "the") { advance(); return parsePrimary(afterPossessive, indexContext); }
		if (l == "true" || l == "false") { advance(); NodeP n = mk(NK::Literal, b); n->lit = Value::boolean(l == "true"); return n; }
		if (ph({"missing", "value"})) { advance(); advance(); NodeP n = mk(NK::Literal, b); n->lit = Value::missing(); return n; }
		if (l == "null") { advance(); NodeP n = mk(NK::Literal, b); n->lit = Value::null(); return n; }
		if (l == "pi") { advance(); NodeP n = mk(NK::Literal, b); n->lit = Value::real(M_PI); return n; }
		if (l == "tab" || l == "linefeed" || l == "space" || l == "quote" || l == "return") {
			advance();
			NodeP n = mk(NK::Literal, b);
			n->lit = Value::text(l == "tab" ? "\t" : l == "linefeed" ? "\n" : l == "space" ? " " : l == "quote" ? "\"" : "\r");
			return n;
		}
		if ((l == "minutes" || l == "hours" || l == "days" || l == "weeks") && !w("of", 1) && !w("in", 1) && !afterPossessive) {
			advance();
			NodeP n = mk(NK::Literal, b);
			n->lit = Value::integer(l == "minutes" ? 60 : l == "hours" ? 3600 : l == "days" ? 86400 : 604800);
			return n;
		}
		if (l == "me") { advance(); return mk(NK::Me, b); }
		if (l == "it") { advance(); return mk(NK::It, b); }
		if (l == "result") { advance(); return mk(NK::Result, b); }
		if (l == "my" || l == "its") {
			bool my = l == "my";
			advance();
			NodeP x = parsePrimary(true);
			NodeP self = mk(my ? NK::Me : NK::It, b);
			if (x->k == NK::Var) {
				NodeP pn = mk(NK::Property, b);
				pn->key.label = x->name;
				pn->name = x->name;
				pn->cont = self;
				x = pn;
			} else {
				attachContainer(x, self);
			}
			x->b = b;
			finish(x);
			return x;
		}
		if (ph({"current", "date"})) { advance(); advance(); NodeP n = mk(NK::Command, b); n->name = "current date"; n->kids.push_back(nullptr); return n; }
		if (ph({"current", "application"})) { advance(); advance(); NodeP n = mk(NK::Var, b); n->name = "current application"; return n; }
		if (ph({"time", "to", "gmt"})) { advance(); advance(); advance(); NodeP n = mk(NK::Command, b); n->name = "time to GMT"; n->kids.push_back(nullptr); return n; }
		if (ph({"display", "dialog"})) { advance(); advance(); return parseDialogCommand("display dialog", b); }
		if (ph({"choose", "folder"})) { advance(); advance(); return parseDialogCommand("choose folder", b); }
		if (l == "application" && !afterPossessive && (at(1).kind == Tok::String || (at(1).kind == Tok::Word && at(1).lower == "id" && at(2).kind == Tok::String))) {
			advance();
			NodeP n = mk(NK::FileSpec, b);
			n->name = acceptW("id") ? "application id" : "application";
			n->kids.push_back(parseIndexExpr());
			finish(n);
			return n;
		}
		if (ph({"do", "shell", "script"})) { advance(); advance(); advance(); return parseCommandArgs("do shell script", b, true); }
		if (ph({"ascii", "character"})) { advance(); advance(); return parseCommandArgs("ASCII character", b, true); }
		if (ph({"ascii", "number"})) { advance(); advance(); return parseCommandArgs("ASCII number", b, true); }
		if (ph({"random", "number"})) { advance(); advance(); return parseCommandArgs("random number", b, false); }
		if (l == "round" && !w("of", 1)) { advance(); return parseCommandArgs("round", b, true); }
		if (l == "offset" && w("of", 1)) {
			advance(); advance();
			NodeP n = mk(NK::Command, b);
			n->name = "offset";
			noIn_++;
			n->kids.push_back(parseExpr());
			noIn_--;
			if (!acceptW("in")) expected("“in”");
			n->labels.push_back({"in", parseExpr()});
			finish(n);
			return n;
		}
		if (l == "log" && !afterPossessive) { advance(); return parseCommandArgs("log", b, true); }
		if (l == "run" && !afterPossessive && !op("(", 1)) { advance(); return parseCommandArgs("run", b, false); }
		if (l == "count" || (l == "number" && (w("of", 1) || w("in", 1)))) {
			advance();
			NodeP n = mk(NK::Command, b);
			n->name = "count";
			if (!acceptW("of")) acceptW("in");
			if (acceptW("each") || acceptW("every")) {
				const ElemClass* ec; std::string nm;
				if (!parseElemClassWord(false, &ec, &nm)) expected("class name");
				n->code = ec ? ec->code : fcc("citm");
				if (!acceptW("of")) acceptW("in");
			}
			{
				// "count text of x", "count words in x": a class filter
				size_t save = p_, saveEnd = lastEnd_;
				const ElemClass* ec; std::string nm;
				if ((parseElemClassWord(true, &ec, &nm) || parseElemClassWord(false, &ec, &nm)) && (w("of") || w("in"))) {
					n->code = ec ? ec->code : fcc("citm");
					advance();
				} else {
					p_ = save; lastEnd_ = saveEnd;
				}
			}
			if (!atEOL() && !w("end") && !w("else") && !op(")") && !op(",") && !op("}")) {
				n->kids.push_back(parseExpr());
			} else {
				n->kids.push_back(nullptr);
			}
			if (acceptW("each")) {
				const ElemClass* ec; std::string nm;
				if (!parseElemClassWord(false, &ec, &nm)) expected("class name");
				n->code = ec ? ec->code : fcc("citm");
			}
			finish(n);
			return n;
		}
		if (l == "continue") {
			advance();
			NodeP call = parsePrimary();
			if (call->k != NK::Call && call->k != NK::LabeledCall) expected("handler call");
			NodeP n = mk(NK::Continue, b);
			n->kids = {call};
			return n;
		}
		if (ph({"posix", "file"})) {
			advance(); advance();
			NodeP n = mk(NK::FileSpec, b);
			n->name = "posix file";
			n->kids.push_back(parseIndexExpr());
			finish(n);
			return n;
		}
		if ((l == "file" || l == "alias") && (at(1).kind == Tok::String || (at(1).kind == Tok::Word && !isReservedWord(at(1).text)) || at(1).kind == Tok::Piped || op("(", 1))) {
			advance();
			NodeP n = mk(NK::FileSpec, b);
			n->name = l;
			n->kids.push_back(parseIndexExpr());
			finish(n);
			return n;
		}
		if (l == "date" && (at(1).kind == Tok::String || at(1).kind == Tok::Piped || op("(", 1) || (at(1).kind == Tok::Word && !isReservedWord(at(1).text)))) {
			advance();
			NodeP n = mk(NK::FileSpec, b);
			n->name = "date";
			n->kids.push_back(parseIndexExpr());
			finish(n);
			maybeOf(n);
			return n;
		}
		// multi-word properties
		{
			static const char* const props2[][3] = {
				{"text", "item", "delimiters"}, {"date", "string", nullptr}, {"time", "string", nullptr},
				{"quoted", "form", nullptr}, {"posix", "path", nullptr}, {"short", "date", "string"},
				{"button", "returned", nullptr}, {"text", "returned", nullptr}, {"gave", "up", nullptr},
				{nullptr, nullptr, nullptr}};
			for (int k = 0; props2[k][0]; k++) {
				bool m = props2[k][2] ? ph({props2[k][0], props2[k][1], props2[k][2]}) : ph({props2[k][0], props2[k][1]});
				if (m) {
					int cnt = props2[k][2] ? 3 : 2;
					std::string nm;
					for (int c = 0; c < cnt; c++) { if (c) nm += " "; nm += props2[k][c]; advance(); }
					NodeP n = mk(NK::Property, b);
					n->name = nm;
					n->key.code = propertyCode(nm);
					maybeOf(n);
					return n;
				}
			}
		}
		// element specifiers
		{
			// ordinals / every / some / middle
			int ord = 0;
			for (int k = 0; kOrdinals[k]; k++) if (l == kOrdinals[k]) ord = k + 1;
			ElemForm form = ElemForm::Index;
			bool special = true;
			if (ord) form = ElemForm::Index;
			else if (l == "last" || l == "back") form = ElemForm::Last;
			else if (l == "front") { form = ElemForm::Index; ord = 1; }
			else if (l == "middle") form = ElemForm::Middle;
			else if (l == "some") form = ElemForm::Some;
			else if (l == "every" || l == "each") form = ElemForm::Every;
			else special = false;
			if (special) {
				advance();
				const ElemClass* ec; std::string nm;
				if (form == ElemForm::Last && w("text") && !w("item", 1)) {
					expected("class name");
				}
				if (!parseElemClassWord(false, &ec, &nm)) expected("class name");
				NodeP n = element(b, ec, form, nm);
				if (ord) {
					NodeP key = mk(NK::Literal, b);
					key->lit = Value::integer(ord);
					n->kids.push_back(key);
				}
				maybeOf(n);
				return n;
			}
			const ElemClass* ec = nullptr;
			std::string nm;
			size_t save = p_;
			size_t saveEnd = lastEnd_;
			// plural forms: every element, or a range
			if (parseElemClassWord(true, &ec, &nm)) {
				if (startsIndex() && !w("of") && !w("in")) {
					NodeP k1 = parseIndexExpr();
					if (acceptW("thru") || acceptW("through")) {
						NodeP k2 = parseIndexExpr();
						NodeP n = element(b, ec, ElemForm::Range, nm);
						n->kids = {k1, k2};
						maybeOf(n);
						return n;
					}
					expected("“thru”");
				}
				if (w("from") && (nm == "character" || nm == "word" || nm == "paragraph" || nm == "item")) {
					advance();
					NodeP k1 = parseIndexExpr();
					if (!acceptW("to")) expected("“to”");
					NodeP k2 = parseIndexExpr();
					NodeP n = element(b, ec, ElemForm::Range, nm);
					n->kids = {k1, k2};
					maybeOf(n);
					return n;
				}
				NodeP n = element(b, ec, ElemForm::Every, nm);
				maybeOf(n);
				return n;
			}
			p_ = save; lastEnd_ = saveEnd;
			if (parseElemClassWord(false, &ec, &nm)) {
				bool isClassWord = ec && ec->code != fcc("cobj") && ec->code != fcc("cha ") && ec->code != fcc("cwor") && ec->code != fcc("cpar");
				if (nm == "text" && acceptW("from")) {
					// text from <spec> to <spec>
					NodeP s1 = parseIndexOrSpec();
					if (!acceptW("to")) expected("“to”");
					NodeP s2 = parseIndexOrSpec();
					NodeP n = element(b, ec, ElemForm::RangeSpec, nm);
					n->kids = {s1, s2};
					maybeOf(n);
					return n;
				}
				if (w("id") && nm == "character") {
					advance();
					NodeP k1 = parseIndexExpr();
					NodeP n = element(b, ec, ElemForm::Id, nm);
					n->kids = {k1};
					maybeOf(n);
					return n;
				}
				if ((w("after") || w("before")) && !isClassWord) {
					bool after = w("after");
					advance();
					NodeP rel = parseContainer();
					NodeP n = element(b, ec, after ? ElemForm::After : ElemForm::Before, nm);
					n->kids = {rel};
					return n;
				}
				if (startsIndex() && !w("of") && !w("in") && !(isClassWord && indexContext)) {
					// class words followed by an identifier are ambiguous; only take literal-ish indexes
					bool ok = true;
					if (isClassWord && cur().kind == Tok::Word && !(nm == "text")) ok = cur().kind == Tok::Word && !isReservedWord(cur().text);
					if (ok) {
						NodeP k1 = parseIndexExpr();
						if (acceptW("thru") || acceptW("through")) {
							NodeP k2 = parseIndexExpr();
							NodeP n = element(b, ec, ElemForm::Range, nm);
							n->kids = {k1, k2};
							maybeOf(n);
							return n;
						}
						NodeP n = element(b, ec, ElemForm::Index, nm);
						n->kids = {k1};
						maybeOf(n);
						return n;
					}
				}
				p_ = save; lastEnd_ = saveEnd;
			}
		}
		// single-word properties
		{
			static const char* const props[] = {
				"length", "class", "contents", "rest", "reverse", "id", "name", "version", "parent",
				"year", "month", "day", "weekday", "hours", "minutes", "seconds", "time", "properties", nullptr};
			for (int k = 0; props[k]; k++) {
				if (l == props[k]) {
					bool isClassLit = (l == "class") && !w("of", 1) && !w("in", 1) && !afterPossessive;
					if (isClassLit) break;
					if ((l == "month" || l == "weekday") && !w("of", 1) && !w("in", 1) && !afterPossessive) break;
					advance();
					NodeP n = mk(NK::Property, b);
					n->name = l;
					n->key.code = propertyCode(l);
					maybeOf(n);
					return n;
				}
			}
		}
		// class names and constants
		{
			static const char* const two[][2] = {{"unicode", "text"}, {"text", "item"}, {nullptr, nullptr}};
			for (int k = 0; two[k][0]; k++) {
				if (ph({two[k][0], two[k][1]})) {
					advance(); advance();
					NodeP n = mk(NK::Literal, b);
					n->lit = Value::cls(termByName(std::string(two[k][0]) + " " + two[k][1])->code);
					return n;
				}
			}
			const Term* term = termByName(l);
			if (term && l != "missing value" && l != "null") {
				advance();
				NodeP n = mk(NK::Literal, b);
				n->lit = term->isClass ? Value::cls(term->code) : Value::constant(term->code);
				return n;
			}
		}
		if (l == "end" && atEOL(1)) {
			// "end" alone is the end position of the implicit target
			advance();
			NodeP n = mk(NK::Property, b);
			n->name = l;
			n->key.code = fcc("end ");
			finish(n);
			return n;
		}
		if ((l == "end" || l == "beginning") && (w("of", 1) || w("in", 1))) {
			advance();
			NodeP n = mk(NK::Property, b);
			n->name = l;
			n->key.code = l == "end" ? fcc("end ") : fcc("bgng");
			maybeOf(n);
			return n;
		}
		if (l == "applescript") { advance(); NodeP n = mk(NK::Var, b); n->name = "AppleScript"; return n; }
		if (l == "text" && w("item", 1)) { advance(); advance(); NodeP n = mk(NK::Literal, b); n->lit = Value::cls(fcc("citm")); return n; }
		if (isReservedWord(t.text) && l != "count") expected("expression");
		return parseIdentifierPrimary(indexContext);
	}

	NodeP parseIndexOrSpec()
	{
		// "text from character 2 to word 3": a specifier, or a plain index
		size_t b = cur().begin;
		const ElemClass* ec; std::string nm;
		size_t save = p_, saveEnd = lastEnd_;
		if (parseElemClassWord(false, &ec, &nm)) {
			NodeP k1 = parseIndexExpr();
			NodeP n = element(b, ec, ElemForm::Index, nm);
			n->kids = {k1};
			return n;
		}
		p_ = save; lastEnd_ = saveEnd;
		return parseIndexExpr();
	}

	NodeP parseChevron()
	{
		const Token& t = cur();
		size_t b = t.begin;
		std::string s = t.text;
		advance();
		NodeP n = mk(NK::Literal, b);
		auto code = [&](size_t off) -> FourCC {
			std::string c = s.substr(off, 4);
			while (c.size() < 4) c += ' ';
			return (FourCC(uint8_t(c[0])) << 24) | (FourCC(uint8_t(c[1])) << 16) | (FourCC(uint8_t(c[2])) << 8) | FourCC(uint8_t(c[3]));
		};
		if (s.compare(0, 6, "class ") == 0) { n->lit = Value::cls(code(6)); return n; }
		if (s.compare(0, 9, "constant ") == 0) { n->lit = Value::constant(code(13)); return n; }
		if (s.compare(0, 5, "data ") == 0) {
			Value v;
			v.type = VT::Data;
			v.s = std::make_shared<const std::string>(s.substr(5));
			n->lit = v;
			return n;
		}
		if (s.compare(0, 6, "event ") == 0) {
			NodeP c = mk(NK::Command, b);
			c->name = "«event " + s.substr(6) + "»";
			if (!atEOL() && startsIndex()) c->kids.push_back(parseExpr());
			else c->kids.push_back(nullptr);
			finish(c);
			return c;
		}
		if (s.compare(0, 9, "property ") == 0) {
			NodeP pn = mk(NK::Property, b);
			pn->key.code = code(9);
			pn->name = s;
			maybeOf(pn);
			return pn;
		}
		throw SyntaxError{"Expected expression but found unknown token.", b, lastEnd_};
	}

	NodeP parseIdentifierPrimary(bool indexContext)
	{
		const Token& t = cur();
		size_t b = t.begin;
		std::string name = t.text;
		std::string lname = t.lower;
		advance();
		if (op("(")) {
			advance();
			NodeP n = mk(NK::Call, b);
			n->name = name;
			int saveIn = noIn_;
			noIn_ = 0;
			skipNewlines();
			if (!acceptOp(")")) {
				for (;;) {
					n->kids.push_back(parseExpr());
					skipNewlines();
					if (acceptOp(")")) break;
					if (!acceptOp(",")) expected("“,” or “)”");
					skipNewlines();
				}
			}
			noIn_ = saveIn;
			finish(n);
			return n;
		}
		if (!indexContext && labeledHandlers_.count(lname) && !noLabels_) {
			size_t len;
			if (w("of") || w("in") || w("given") || w("with") || w("without") || isLabelAt(0, &len)) {
				return parseLabeledCall(name, b);
			}
		}
		if (!indexContext && (w("of") || (w("in") && !noIn_))) {
			NodeP n = mk(NK::Property, b);
			n->name = name;
			n->key.label = name;
			maybeOf(n);
			return n;
		}
		NodeP n = mk(NK::Var, b);
		n->name = name;
		return n;
	}

	NodeP parseLabeledCall(const std::string& name, size_t b)
	{
		NodeP n = mk(NK::LabeledCall, b);
		n->name = name;
		noLabels_++;
		if (w("of") || w("in")) {
			advance();
			n->kids.push_back(parseExpr());
		} else {
			n->kids.push_back(nullptr);
		}
		for (;;) {
			size_t len;
			if (isLabelAt(0, &len)) {
				std::string label = cur().lower;
				if (len == 2) label += " " + at(1).lower;
				if (label == "through") label = "thru";
				for (size_t k = 0; k < len; k++) advance();
				n->labels.push_back({label, parseExpr()});
				continue;
			}
			break;
		}
		noLabels_--;
		for (;;) {
			if (acceptW("given")) {
				for (;;) {
					std::string label = parseIdentifier("parameter name");
					if (!acceptOp(":")) expected("“:”");
					n->labels.push_back({"given:" + label, parseExpr()});
					if (!acceptOp(",")) break;
				}
				continue;
			}
			if (w("with") || w("without")) {
				bool val = w("with");
				advance();
				for (;;) {
					std::string label = parseIdentifier("parameter name");
					NodeP lit = mk(NK::Literal, b);
					lit->lit = Value::boolean(val);
					n->labels.push_back({"given:" + label, lit});
					if (acceptOp(",") || acceptW("and")) continue;
					break;
				}
				continue;
			}
			break;
		}
		finish(n);
		return n;
	}

	// The parameters of the Standard Additions commands that show a dialog.  A boolean
	// parameter is also written "with x" or "without x".
	NodeP parseDialogCommand(const std::string& name, size_t b)
	{
		struct Param { const char* label; std::initializer_list<const char*> words; bool boolean; };
		static const Param dialog[] = {
			{"default answer", {"default", "answer"}, false}, {"hidden answer", {"hidden", "answer"}, true},
			{"buttons", {"buttons"}, false}, {"default button", {"default", "button"}, false},
			{"cancel button", {"cancel", "button"}, false}, {"with title", {"with", "title"}, false},
			{"with icon", {"with", "icon"}, false}, {"giving up after", {"giving", "up", "after"}, false},
		};
		static const Param folder[] = {
			{"with prompt", {"with", "prompt"}, false}, {"default location", {"default", "location"}, false},
			{"invisibles", {"invisibles"}, true},
			{"multiple selections allowed", {"multiple", "selections", "allowed"}, true},
			{"showing package contents", {"showing", "package", "contents"}, true},
		};
		bool isDialog = name == "display dialog";
		const Param* params = isDialog ? dialog : folder;
		size_t count = isDialog ? sizeof(dialog) / sizeof(*dialog) : sizeof(folder) / sizeof(*folder);
		auto accept = [&](const Param& p) {
			size_t save = p_, saveEnd = lastEnd_;
			for (const char* word : p.words)
				if (!acceptW(word)) { p_ = save; lastEnd_ = saveEnd; return false; }
			return true;
		};
		auto literal = [&](const Value& v) {
			NodeP m = mk(NK::Literal, b);
			m->lit = v;
			return m;
		};

		NodeP n = mk(NK::Command, b);
		n->name = name;
		bool direct = isDialog && !atEOL() && !w("end") && !w("else") && !op(")") && !op(",") && !op("}");
		if (direct) {
			noLabels_++;
			n->kids.push_back(parseExpr());
			noLabels_--;
		} else {
			n->kids.push_back(nullptr);
		}
		for (;;) {
			bool found = false;
			for (size_t k = 0; k < count && !found; k++) {
				const Param& p = params[k];
				if (p.boolean && (w("with") || w("without"))) {
					bool value = w("with");
					size_t save = p_, saveEnd = lastEnd_;
					advance();
					if (accept(p)) { n->labels.push_back({p.label, literal(Value::boolean(value))}); found = true; }
					else { p_ = save; lastEnd_ = saveEnd; }
				} else if (accept(p)) {
					static const char* const icons[] = {"stop", "note", "caution"};
					NodeP value;
					if (std::string(p.label) == "with icon")
						for (const char* icon : icons)
							if (acceptW(icon)) { value = literal(Value::text(icon)); break; }
					if (!value) {
						noLabels_++;
						value = parseExpr();
						noLabels_--;
					}
					n->labels.push_back({p.label, value});
					found = true;
				}
			}
			if (!found) break;
		}
		finish(n);
		return n;
	}

	NodeP parseCommandArgs(const std::string& name, size_t b, bool needsDirect)
	{
		NodeP n = mk(NK::Command, b);
		n->name = name;
		bool hasDirect = !atEOL() && !w("from") && !w("with") && !w("without") && !w("rounding") && !w("end")
			&& !w("else") && !op(")") && !op(",") && !op("}");
		(void) needsDirect;
		if (hasDirect) {
			noLabels_++;
			n->kids.push_back(parseExpr());
			noLabels_--;
		} else {
			n->kids.push_back(nullptr);
		}
		for (;;) {
			if (acceptW("from")) { n->labels.push_back({"from", parseExpr()}); continue; }
			if (acceptW("to")) { n->labels.push_back({"to", parseExpr()}); continue; }
			if (acceptPh({"with", "seed"})) { n->labels.push_back({"seed", parseExpr()}); continue; }
			if (acceptW("rounding")) {
				std::string mode;
				if (acceptW("up")) mode = "up";
				else if (acceptW("down")) mode = "down";
				else if (acceptPh({"toward", "zero"})) mode = "toward zero";
				else if (acceptPh({"to", "nearest"})) mode = "to nearest";
				else if (acceptPh({"as", "taught", "in", "school"})) mode = "as taught in school";
				else expected("rounding direction");
				NodeP m = mk(NK::Literal, b);
				m->lit = Value::text(mode);
				n->labels.push_back({"rounding", m});
				continue;
			}
			if (w("with") || w("without")) {
				bool val = w("with");
				size_t save = p_, saveEnd = lastEnd_;
				advance();
				if (acceptPh({"altering", "line", "endings"})) {
					NodeP m = mk(NK::Literal, b);
					m->lit = Value::boolean(val);
					n->labels.push_back({"altering line endings", m});
					continue;
				}
				if (acceptPh({"administrator", "privileges"})) {
					NodeP m = mk(NK::Literal, b);
					m->lit = Value::boolean(val);
					n->labels.push_back({"administrator privileges", m});
					continue;
				}
				p_ = save; lastEnd_ = saveEnd;
			}
			break;
		}
		finish(n);
		return n;
	}

	NodeP parseListOrRecord()
	{
		size_t b = cur().begin;
		advance(); // {
		skipNewlines();
		if (acceptOp("}")) {
			NodeP n = mk(NK::ListLit, b);
			return n;
		}
		bool isRecord = (cur().kind == Tok::Word || cur().kind == Tok::Piped) && op(":", 1);
		if (!isRecord && (cur().kind == Tok::Word) && op(":", 2) && ph({"text", "item"})) isRecord = true;
		if (isRecord) {
			NodeP n = mk(NK::RecordLit, b);
			for (;;) {
				skipNewlines();
				RecordKey key;
				const Token& lt = cur();
				if (lt.kind == Tok::Piped) {
					key.label = lt.text;
					advance();
				} else if (lt.kind == Tok::Word) {
					std::string nm = lt.lower;
					std::string text = lt.text;
					advance();
					if (cur().kind == Tok::Word && !op(":")) { nm += " " + cur().lower; text += " " + cur().text; advance(); }
					FourCC c = propertyCode(nm);
					if (c) key.code = c;
					else key.label = text;
				} else {
					expected("“,” or “}”");
				}
				if (!acceptOp(":")) expected("“:”");
				NodeP v = parseExpr();
				n->keys.push_back(key);
				n->kids.push_back(v);
				skipNewlines();
				if (acceptOp("}")) break;
				if (!acceptOp(",")) expected("“,” or “}”");
			}
			finish(n);
			return n;
		}
		NodeP n = mk(NK::ListLit, b);
		int saveIn = noIn_, saveLabels = noLabels_;
		noIn_ = 0; noLabels_ = 0;
		for (;;) {
			skipNewlines();
			if (cur().kind == Tok::Newline && cur().text != "\n") expected("expression");
			n->kids.push_back(parseExpr());
			if (cur().kind == Tok::Newline && cur().text != "\n") expected("“,” or “}”");
			skipNewlines();
			if (acceptOp("}")) break;
			if (!acceptOp(",")) expected("“,” or “}”");
		}
		noIn_ = saveIn; noLabels_ = saveLabels;
		finish(n);
		return n;
	}

	// ---- constant folding of numeric literals ----
	NodeP fold(const NodeP& n)
	{
		auto isNum = [](const NodeP& x) { return x->k == NK::Literal && x->lit.isNumber(); };
		if (n->k == NK::Unary && (n->op == "-" || n->op == "+") && isNum(n->kids[0])) {
			NodeP r = mk(NK::Literal, n->b);
			r->e = n->e;
			const Value& v = n->kids[0]->lit;
			if (n->op == "+") r->lit = v;
			else if (v.type == VT::Integer) r->lit = Value::integer(-v.i);
			else r->lit = Value::real(-v.r);
			r->folded = true;
			return r;
		}
		if (n->k == NK::Binary && isNum(n->kids[0]) && isNum(n->kids[1])) {
			const Value& a = n->kids[0]->lit;
			const Value& c = n->kids[1]->lit;
			bool ints = a.type == VT::Integer && c.type == VT::Integer;
			double x = a.num(), y = c.num();
			Value r;
			const std::string& o = n->op;
			if (o == "+" || o == "-") {
				if (ints) {
					long long s = o == "+" ? a.i + c.i : a.i - c.i;
					if (s < INT32_MIN || s > INT32_MAX) r = Value::real(double(s)); else r = Value::integer(s);
				} else r = Value::real(o == "+" ? x + y : x - y);
			} else if (o == "*") {
				if (ints) {
					long long s = a.i * c.i;
					if (s < -kMaxInt || s > kMaxInt) r = Value::real(double(s)); else r = Value::integer(s);
				} else r = Value::real(x * y);
			} else if (o == "/") {
				if (y == 0) return n;
				r = Value::real(x / y);
			} else if (o == "^") {
				double p = std::pow(x, y);
				if (std::isnan(p) || std::isinf(p)) return n;
				r = Value::real(p);
			} else {
				return n;
			}
			if (r.type == VT::Real && (std::isinf(r.r) || std::isnan(r.r))) return n;
			NodeP f = mk(NK::Literal, n->b);
			f->e = n->e;
			f->lit = r;
			f->folded = true;
			return f;
		}
		return n;
	}
};

} // namespace

std::string eventHandlerKey(const std::string& codes)
{
	std::u32string u = utf8Decode("«event " + codes + "»");
	for (auto& c : u) c = simpleLower(c);
	return utf8Encode(u);
}

ScriptDefP parseScript(const std::string& source)
{
	Parser p(source);
	try {
		return p.run();
	} catch (SyntaxError& e) {
		if (!e.number)
			e.number = e.message.find("can’t go after") != std::string::npos ? -2740 : -2741;
		if (e.message.find("%VALUE%") != std::string::npos) {
			// "Can't set <target> to <value>": fill in the value text from the statement
			size_t to = source.find(" to ", e.begin);
			size_t eol = source.find_first_of("\r\n", e.begin);
			if (eol == std::string::npos) eol = source.size();
			std::string value = (to != std::string::npos && to < eol) ? source.substr(to + 4, eol - to - 4) : "";
			e.message.replace(e.message.find("%VALUE%"), 7, value);
			e.end = eol;
		}
		throw;
	}
}

} // namespace as
