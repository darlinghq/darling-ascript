// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host implementation for POSIX systems (the test driver; Darling will provide its own).

#ifndef AS_POSIX_HOST_H
#define AS_POSIX_HOST_H

#include "../core/host.h"

namespace as {

class PosixHost : public Host {
public:
	double now() override;
	long gmtOffset() override;
	ShellResult runShell(const std::string& command) override;
	void log(const std::string& line) override;
	std::string bootVolumeName() override;
	std::string canonicalPath(const std::string& posixPath) override;
	unsigned randomSeed() override;
};

} // namespace as

#endif
