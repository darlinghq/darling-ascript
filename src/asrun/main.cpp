// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// asrun: test driver with osascript-like options.
//
//   asrun [-s h|s] [-e statement]... [file|-] [--locale=us|europe]
//
// Prints the script's result like osascript does (human-readable by default, source
// form with -s s) and reports errors as "<file>:<start>:<end>: <kind> error: <message>
// (<number>)" on standard error, exiting with status 1.

#include "../core/lexer.h"
#include "../core/runtime.h"
#include "../core/scpt.h"
#include "../core/text.h"
#include "../host/posix_host.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <pthread.h>
#include <sstream>
#include <string>
#include <vector>

using namespace as;

namespace {

struct Job {
	std::string source;
	std::string label;    // file name prefix for diagnostics ("" for -e)
	bool sourceForm = false;
	bool decompileOnly = false; // --decompile: print a compiled script's source
	LocaleSettings locale;
	int status = 0;
};

std::string range(const std::string& src, size_t b, size_t e)
{
	return std::to_string(utf16Length(src, b)) + ":" + std::to_string(utf16Length(src, e));
}

void* runJob(void* arg)
{
	Job* job = static_cast<Job*>(arg);
	PosixHost host;
	Interpreter interp(&host, job->locale);
	std::string prefix = job->label.empty() ? "" : job->label + ":";
	SavedState saved;
	if (isCompiledScript(job->source)) {
		try {
			std::string compiled = job->source;
			job->source = interp.decompile(compiled);
			// the values osascript saved in the file after earlier runs
			readScriptState(compiled, &saved);
		} catch (ScptError& e) {
			fprintf(stderr, "%s %s\n", prefix.c_str(), e.message.c_str());
			job->status = 1;
			return nullptr;
		}
		if (job->decompileOnly) {
			// as osadecompile, which writes return characters as line feeds
			std::string out = job->source;
			for (auto& c : out) if (c == '\r') c = '\n';
			fwrite(out.data(), 1, out.size(), stdout);
			job->status = 0;
			return nullptr;
		}
	}
	try {
		ScriptP script = interp.compile(job->source);
		interp.restoreState(script, saved);
		RunOptions options;
		// osascript gives the run handler the list of the arguments
		options.argument = Value::newList();
		std::optional<Value> r = interp.execute(script, nullptr, options);
		if (r) {
			std::string out = job->sourceForm ? sourceForm(*r) : humanForm(*r);
			// osascript writes return characters in results as line feeds
			for (auto& c : out) if (c == '\r') c = '\n';
			fwrite(out.data(), 1, out.size(), stdout);
			fputc('\n', stdout);
		}
		job->status = 0;
	} catch (SyntaxError& e) {
		std::string where = e.noRange ? prefix.empty() ? "" : prefix : prefix + range(job->source, e.begin, e.end) + ":";
		if (e.noRange && !prefix.empty()) where = prefix;
		fprintf(stderr, "%s script error: %s (%d)\n", where.c_str(), e.message.c_str(), e.number);
		job->status = 1;
	} catch (ScriptError& e) {
		std::string where = prefix;
		if (!e.noRange) {
			size_t b = e.b, en = e.e;
			if (!e.hasRange) { b = 0; en = 0; }
			where += range(job->source, b, en) + ":";
		}
		fprintf(stderr, "%s execution error: %s (%d)\n", where.c_str(), e.messageText().c_str(), e.number);
		job->status = 1;
	}
	fflush(stdout);
	return nullptr;
}

void usage()
{
	fprintf(stderr, "usage: asrun [-s h|s] [-e statement]... [file|-] [--locale=us|europe|europe-10.14] [--decompile]\n");
	exit(2);
}

} // namespace

int main(int argc, char** argv)
{
	Job job;
	std::vector<std::string> statements;
	std::string file;
	const char* loc = getenv("AS_LOCALE");
	std::string localeName = loc ? loc : "us";
	for (int i = 1; i < argc; i++) {
		std::string a = argv[i];
		if (a == "-e") {
			if (++i >= argc) usage();
			statements.push_back(argv[i]);
		} else if (a == "-s") {
			if (++i >= argc) usage();
			job.sourceForm = strchr(argv[i], 's') != nullptr;
		} else if (a.compare(0, 2, "-s") == 0 && a.size() > 2) {
			job.sourceForm = a.find('s', 2) != std::string::npos;
		} else if (a == "--decompile") {
			job.decompileOnly = true;
		} else if (a.compare(0, 9, "--locale=") == 0) {
			localeName = a.substr(9);
		} else if (file.empty() && statements.empty()) {
			file = a;
			break; // further arguments belong to the script
		} else {
			break;
		}
	}
	if (localeName == "europe" || localeName == "cz") {
		job.locale.decimal = ',';
		job.locale.dateStyle = LocaleSettings::Europe;
		job.locale.twelveHourClock = false;
	} else if (localeName == "europe-10.14") {
		job.locale.decimal = ',';
		job.locale.dateStyle = LocaleSettings::EuropeComma;
		job.locale.britishSpelling = true;
		job.locale.twelveHourClock = false;
		job.locale.strictDateFields = true;
	}
	if (!statements.empty()) {
		for (size_t k = 0; k < statements.size(); k++) {
			if (k) job.source += "\n";
			job.source += statements[k];
		}
	} else if (file.empty() || file == "-") {
		std::stringstream ss;
		ss << std::cin.rdbuf();
		job.source = ss.str();
	} else {
		std::ifstream in(file, std::ios::binary);
		if (!in) {
			fprintf(stderr, "asrun: %s: No such file or directory\n", file.c_str());
			return 1;
		}
		std::stringstream ss;
		ss << in.rdbuf();
		job.source = ss.str();
		job.label = file;
	}
	// Deep recursion in scripts needs a deep native stack.
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 512u * 1024 * 1024);
	pthread_t t;
	if (pthread_create(&t, &attr, runJob, &job) != 0) {
		runJob(&job);
	} else {
		pthread_join(t, nullptr);
	}
	return job.status;
}
