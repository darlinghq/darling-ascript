// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later

#include "posix_host.h"

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

namespace as {

// Seconds between 1904-01-01 and 1970-01-01.
static const long long kEpochDelta = 2082844800LL;

double PosixHost::now()
{
	time_t t = time(nullptr);
	struct tm lt;
	localtime_r(&t, &lt);
	return double((long long) t + lt.tm_gmtoff + kEpochDelta);
}

long PosixHost::gmtOffset()
{
	time_t t = time(nullptr);
	struct tm lt;
	localtime_r(&t, &lt);
	return lt.tm_gmtoff;
}

ShellResult PosixHost::runShell(const std::string& command)
{
	ShellResult r;
	int outPipe[2], errPipe[2];
	if (pipe(outPipe) != 0 || pipe(errPipe) != 0) {
		r.status = -1;
		r.err = strerror(errno);
		return r;
	}
	pid_t pid = fork();
	if (pid == 0) {
		dup2(outPipe[1], 1);
		dup2(errPipe[1], 2);
		close(outPipe[0]); close(outPipe[1]);
		close(errPipe[0]); close(errPipe[1]);
		int devnull = open("/dev/null", 0);
		if (devnull >= 0) { dup2(devnull, 0); close(devnull); }
		execl("/bin/sh", "sh", "-c", command.c_str(), (char*) nullptr);
		_exit(127);
	}
	close(outPipe[1]);
	close(errPipe[1]);
	struct pollfd fds[2] = {{outPipe[0], POLLIN, 0}, {errPipe[0], POLLIN, 0}};
	int open_ = 2;
	char buf[4096];
	while (open_ > 0) {
		if (poll(fds, 2, -1) < 0) {
			if (errno == EINTR) continue;
			break;
		}
		for (int i = 0; i < 2; i++) {
			if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
			ssize_t n = read(fds[i].fd, buf, sizeof buf);
			if (n <= 0) {
				close(fds[i].fd);
				fds[i].fd = -1;
				open_--;
				continue;
			}
			(i == 0 ? r.out : r.err).append(buf, size_t(n));
		}
	}
	int status = 0;
	waitpid(pid, &status, 0);
	if (WIFEXITED(status)) r.status = WEXITSTATUS(status);
	else r.status = 128 + WTERMSIG(status);
	return r;
}

void PosixHost::log(const std::string& line)
{
	fprintf(stderr, "%s\n", line.c_str());
}

std::string PosixHost::bootVolumeName()
{
	const char* v = getenv("AS_BOOT_VOLUME");
	return v ? v : "Macintosh HD";
}

std::string PosixHost::canonicalPath(const std::string& posixPath)
{
	char buf[PATH_MAX];
	if (realpath(posixPath.c_str(), buf)) return buf;
	// resolve the directory part when the file itself does not exist
	size_t slash = posixPath.rfind('/');
	if (slash != std::string::npos && slash > 0) {
		std::string dir = posixPath.substr(0, slash);
		if (realpath(dir.c_str(), buf)) return std::string(buf) + posixPath.substr(slash);
	}
	return posixPath;
}

unsigned PosixHost::randomSeed()
{
	struct timeval tv;
	gettimeofday(&tv, nullptr);
	return unsigned(tv.tv_sec ^ tv.tv_usec ^ getpid());
}

} // namespace as
