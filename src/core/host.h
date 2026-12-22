// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Everything the language core needs from the operating system goes through this
// interface, so the core itself stays portable.  The OSA component in Darling will
// provide an implementation that also sends Apple events and loads scripting additions.

#ifndef AS_HOST_H
#define AS_HOST_H

#include <string>
#include <vector>

namespace as {

struct ShellResult {
	std::string out, err;
	int status = 0;
};

// The outcome of a command that asks the user something.
enum class UIStatus {
	Done,
	Cancelled,
	Unavailable, // there is no way to show anything to a user
};

// Standard Additions "display dialog".  Buttons are numbered from 1; 0 means none.
struct DialogRequest {
	std::string text, title, answer;
	bool hasAnswer = false, hiddenAnswer = false;
	std::vector<std::string> buttons;
	int defaultButton = 0, cancelButton = 0;
	enum Icon { NoIcon, Stop, Note, Caution } icon = NoIcon;
	double giveUpSeconds = 0; // 0: wait for the user
};

struct DialogReply {
	int button = 0; // 0: the dialog gave up
	std::string answer;
};

// Standard Additions "choose folder".
struct ChooseFolderRequest {
	std::string prompt, defaultLocation; // POSIX path, or empty
	bool invisibles = false, multiple = false, packageContents = false;
};

class Host {
public:
	virtual ~Host() {}
	// Local time as seconds since 1904-01-01 00:00 (the classic Mac epoch).
	virtual double now() = 0;
	// Seconds east of GMT for the current time zone.
	virtual long gmtOffset() = 0;
	virtual ShellResult runShell(const std::string& command) = 0;
	// Output of the "log" command.
	virtual void log(const std::string& line) = 0;
	// Name of the boot volume for HFS-style paths ("Macintosh HD").
	virtual std::string bootVolumeName() = 0;
	// Canonical form of a POSIX path (symbolic links resolved where possible).
	virtual std::string canonicalPath(const std::string& posixPath) { return posixPath; }
	virtual unsigned randomSeed() = 0;
	// The dialogs of the Standard Additions.  A host without a user interface keeps
	// these, which report that no user interaction is possible.
	virtual UIStatus displayDialog(const DialogRequest&, DialogReply&) { return UIStatus::Unavailable; }
	// Fills in the chosen folders' POSIX paths.
	virtual UIStatus chooseFolder(const ChooseFolderRequest&, std::vector<std::string>&) { return UIStatus::Unavailable; }
};

// Regional settings that affect coercions and date formatting.
struct LocaleSettings {
	char decimal = '.';
	// Date formatting / parsing style.
	enum DateStyle {
		US,      // "Sunday, January 2, 2000 at 12:00:00 AM", numeric dates m/d/y
		Europe,  // "Sunday 2 January 2000 at 0:00:00", numeric dates d/m/y
		EuropeComma, // "Sunday, 2 January 2000 at 00:00:00" (older CLDR data, macOS 10.14)
	} dateStyle = US;
	// British spellings in messages ("User cancelled."), as English with a European
	// region showed on macOS 10.14.
	bool britishSpelling = false;
	// Whether "AM"/"PM" are recognised when parsing times; a region with a 24-hour
	// clock ignored them.
	bool twelveHourClock = true;
	// Whether numeric date fields out of range (day 32, month 13) are rejected rather
	// than carried over into the next month or year: macOS 10.14 rejected them,
	// macOS 26 carries them over.
	bool strictDateFields = false;
};

} // namespace as

#endif
