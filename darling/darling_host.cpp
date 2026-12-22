// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later

#include "darling_host.h"

#include <CoreFoundation/CoreFoundation.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace as {

namespace {

std::string utf8(CFStringRef s)
{
	if (!s)
		return std::string();
	CFIndex len = CFStringGetLength(s);
	CFIndex max = CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8) + 1;
	std::string out(size_t(max), '\0');
	if (!CFStringGetCString(s, &out[0], max, kCFStringEncodingUTF8))
		return std::string();
	out.resize(strlen(out.c_str()));
	return out;
}

// The pattern of a date or time style of the current locale
std::string formatPattern(CFLocaleRef locale, CFDateFormatterStyle dateStyle, CFDateFormatterStyle timeStyle)
{
	CFDateFormatterRef f = CFDateFormatterCreate(nullptr, locale, dateStyle, timeStyle);
	if (!f)
		return std::string();
	std::string pattern = utf8(CFDateFormatterGetFormat(f));
	CFRelease(f);
	return pattern;
}

} // namespace

ShellResult DarlingHost::runShell(const std::string& command)
{
	ShellResult r;
	int outPipe[2], errPipe[2];
	if (pipe(outPipe) != 0) {
		r.status = -1;
		r.err = strerror(errno);
		return r;
	}
	if (pipe(errPipe) != 0) {
		r.status = -1;
		r.err = strerror(errno);
		close(outPipe[0]);
		close(outPipe[1]);
		return r;
	}

	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&actions, outPipe[1], 1);
	posix_spawn_file_actions_adddup2(&actions, errPipe[1], 2);
	posix_spawn_file_actions_addclose(&actions, outPipe[0]);
	posix_spawn_file_actions_addclose(&actions, outPipe[1]);
	posix_spawn_file_actions_addclose(&actions, errPipe[0]);
	posix_spawn_file_actions_addclose(&actions, errPipe[1]);

	const char* argv[] = {"sh", "-c", command.c_str(), nullptr};
	pid_t pid;
	int err = posix_spawn(&pid, "/bin/sh", &actions, nullptr, const_cast<char* const*>(argv), environ);
	posix_spawn_file_actions_destroy(&actions);
	close(outPipe[1]);
	close(errPipe[1]);
	if (err != 0) {
		close(outPipe[0]);
		close(errPipe[0]);
		r.status = 127;
		r.err = strerror(err);
		return r;
	}

	struct pollfd fds[2] = {{outPipe[0], POLLIN, 0}, {errPipe[0], POLLIN, 0}};
	int open = 2;
	char buf[4096];
	while (open > 0) {
		if (poll(fds, 2, -1) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		for (int i = 0; i < 2; i++) {
			if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			ssize_t n = read(fds[i].fd, buf, sizeof buf);
			if (n <= 0) {
				close(fds[i].fd);
				fds[i].fd = -1;
				open--;
				continue;
			}
			(i == 0 ? r.out : r.err).append(buf, size_t(n));
		}
	}
	for (int i = 0; i < 2; i++) {
		if (fds[i].fd >= 0)
			close(fds[i].fd);
	}

	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	if (WIFEXITED(status))
		r.status = WEXITSTATUS(status);
	else
		r.status = 128 + WTERMSIG(status);
	return r;
}

std::string DarlingHost::bootVolumeName()
{
	std::string name;
	CFURLRef root = CFURLCreateWithFileSystemPath(nullptr, CFSTR("/"), kCFURLPOSIXPathStyle, true);
	if (root) {
		CFStringRef volume = nullptr;
		if (CFURLCopyResourcePropertyForKey(root, kCFURLVolumeNameKey, &volume, nullptr) && volume) {
			name = utf8(volume);
			CFRelease(volume);
		}
		CFRelease(root);
	}
	return name.empty() ? PosixHost::bootVolumeName() : name;
}

unsigned DarlingHost::randomSeed()
{
	return arc4random();
}

LocaleSettings DarlingHost::localeSettings()
{
	LocaleSettings settings;
	CFLocaleRef locale = CFLocaleCopyCurrent();
	if (!locale)
		return settings;

	CFStringRef decimal = (CFStringRef) CFLocaleGetValue(locale, kCFLocaleDecimalSeparator);
	std::string d = utf8(decimal);
	if (d.size() == 1)
		settings.decimal = d[0];

	// Day before month in the short date format: the European date order
	std::string date = formatPattern(locale, kCFDateFormatterShortStyle, kCFDateFormatterNoStyle);
	size_t day = date.find('d'), month = date.find('M');
	if (day != std::string::npos && month != std::string::npos && day < month)
		settings.dateStyle = LocaleSettings::Europe;

	// No AM/PM marker in the time format: a 24-hour clock
	std::string time = formatPattern(locale, kCFDateFormatterNoStyle, kCFDateFormatterShortStyle);
	if (!time.empty() && time.find('a') == std::string::npos)
		settings.twelveHourClock = false;

	CFRelease(locale);
	return settings;
}

} // namespace as
