// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The host services of the AppleScript component in Darling.

#ifndef AS_DARLING_HOST_H
#define AS_DARLING_HOST_H

#include "../src/host/posix_host.h"

namespace as {

class DarlingHost : public PosixHost {
public:
	// do shell script: /bin/sh -c through posix_spawn, which is safe in the
	// multithreaded processes that load the component
	ShellResult runShell(const std::string& command) override;
	// the name of the volume mounted at /
	std::string bootVolumeName() override;
	unsigned randomSeed() override;
	// the dialogs of the Standard Additions, shown with AppKit (dialogs.mm)
	UIStatus displayDialog(const DialogRequest& request, DialogReply& reply) override;
	UIStatus chooseFolder(const ChooseFolderRequest& request, std::vector<std::string>& paths) override;
	// the formats of the user's region (decimal separator, date order, clock)
	LocaleSettings localeSettings();
};

} // namespace as

#endif
