// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Calendar arithmetic, date formatting and date parsing.  Dates count seconds from
// 1904-01-01 00:00 in local time, like the Apple Event typeLongDateTime.

#include "runtime.h"
#include "text.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace as {

namespace {

const char* const kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August",
	"September", "October", "November", "December"};
const char* const kWeekdays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

// Days since 1970-01-01 in the proleptic Gregorian calendar.
long long daysFromCivil(long long y, long long m, long long d)
{
	y -= m <= 2;
	long long era = (y >= 0 ? y : y - 399) / 400;
	long long yoe = y - era * 400;
	long long mp = (m + 9) % 12;
	long long doy = (153 * mp + 2) / 5 + d - 1;
	long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

void civilFromDays(long long z, int* y, int* m, int* d)
{
	z += 719468;
	long long era = (z >= 0 ? z : z - 146096) / 146097;
	long long doe = z - era * 146097;
	long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	long long yy = yoe + era * 400;
	long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	long long mp = (5 * doy + 2) / 153;
	*d = int(doy - (153 * mp + 2) / 5 + 1);
	*m = int(mp < 10 ? mp + 3 : mp - 9);
	*y = int(yy + (*m <= 2));
}

const long long kDays1904 = daysFromCivil(1904, 1, 1);

long long floorDiv(long long a, long long b)
{
	long long q = a / b;
	if ((a % b != 0) && ((a < 0) != (b < 0))) q--;
	return q;
}

} // namespace

DateParts splitDate(double secs)
{
	long long s = (long long) std::floor(secs);
	long long days = floorDiv(s, 86400);
	long long rem = s - days * 86400;
	DateParts p;
	long long d70 = days + kDays1904;
	civilFromDays(d70, &p.year, &p.month, &p.day);
	p.hours = int(rem / 3600);
	p.minutes = int((rem / 60) % 60);
	p.seconds = int(rem % 60);
	p.weekday = int(((d70 + 4) % 7 + 7) % 7) + 1;
	return p;
}

double joinDate(long long year, long long month, long long day, long long secsOfDay)
{
	long long m0 = month - 1;
	year += floorDiv(m0, 12);
	m0 -= floorDiv(m0, 12) * 12;
	long long days = daysFromCivil(year, m0 + 1, 1) + (day - 1) - kDays1904;
	return double(days * 86400 + secsOfDay);
}

std::string formatDate(double secs)
{
	DateParts p = splitDate(secs);
	Interpreter* in = Interpreter::current();
	LocaleSettings::DateStyle style = in ? in->locale().dateStyle : LocaleSettings::US;
	char buf[128];
	if (style == LocaleSettings::EuropeComma) {
		snprintf(buf, sizeof buf, "%s, %d %s %d at %02d:%02d:%02d", kWeekdays[p.weekday - 1], p.day, kMonths[p.month - 1],
			p.year, p.hours, p.minutes, p.seconds);
	} else if (style == LocaleSettings::Europe) {
		snprintf(buf, sizeof buf, "%s %d %s %d at %d:%02d:%02d", kWeekdays[p.weekday - 1], p.day, kMonths[p.month - 1],
			p.year, p.hours, p.minutes, p.seconds);
	} else {
		int h12 = p.hours % 12;
		if (h12 == 0) h12 = 12;
		snprintf(buf, sizeof buf, "%s, %s %d, %d at %d:%02d:%02d %s", kWeekdays[p.weekday - 1], kMonths[p.month - 1],
			p.day, p.year, h12, p.minutes, p.seconds, p.hours < 12 ? "AM" : "PM");
	}
	return buf;
}

// Parses the usual written forms of dates and times: month names, weekday names
// (ignored), numeric dates in the locale's order, "h:mm[:ss]" times with optional AM/PM.
// Missing parts are taken from the base date; a text with only a time keeps the base
// date's day.
//
// Numeric dates always follow the locale's field order, also when the first field
// looks like a year ("2019-03-04" in a day/month/year region is day 2019 of March
// 2004), and out-of-range fields carry over unless the locale is strict.  Parsing
// stops at letters written directly after digits, so "2019-03-04T05:06" has no time.
// A two-digit year is in 1950..2049; a year written with one digit is taken as is.
double Interpreter::parseDate(const std::string& s, double base, bool* ok)
{
	*ok = false;
	DateParts bp = splitDate(base);
	struct T { bool num; long long v; std::string word; char sep; int digits; };
	std::vector<T> toks;
	std::u32string u = utf8Decode(s);
	auto isLetter = [](char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c > 0x7F; };
	for (size_t i = 0; i < u.size();) {
		char32_t c = u[i];
		if (c >= '0' && c <= '9') {
			long long v = 0;
			int digits = 0;
			while (i < u.size() && u[i] >= '0' && u[i] <= '9') {
				if (v < 100000000) v = v * 10 + (u[i] - '0');
				digits++;
				i++;
			}
			toks.push_back({true, v, "", 0, digits});
			if (i < u.size() && isLetter(u[i]))
				break;
			continue;
		}
		if (isLetter(c)) {
			std::u32string w;
			while (i < u.size() && isLetter(u[i])) w += simpleLower(u[i++]);
			toks.push_back({false, 0, utf8Encode(w), 0, 0});
			continue;
		}
		if (c == ':' || c == '/' || c == '.' || c == '-') toks.push_back({false, 0, "", char(c), 0});
		i++;
	}
	long long year = bp.year, month = bp.month, day = bp.day;
	int yearDigits = 4;
	long long hour = -1, minute = 0, second = 0;
	bool pm = false, am = false;
	std::vector<std::pair<long long, int>> dateNums;
	bool haveMonthName = false, haveDate = false;
	for (size_t i = 0; i < toks.size(); i++) {
		const T& t = toks[i];
		if (t.num) {
			if (i + 1 < toks.size() && toks[i + 1].sep == ':') {
				hour = t.v;
				size_t j = i + 2;
				if (j < toks.size() && toks[j].num) { minute = toks[j].v; j++; }
				if (j + 1 < toks.size() && toks[j].sep == ':' && toks[j + 1].num) { second = toks[j + 1].v; j += 2; }
				i = j - 1;
				continue;
			}
			dateNums.push_back({t.v, t.digits});
			continue;
		}
		if (!t.word.empty()) {
			for (int k = 0; k < 12; k++) {
				std::string m = kMonths[k];
				for (auto& ch : m) ch = tolower((unsigned char) ch);
				if (t.word == m || (t.word.size() >= 3 && m.compare(0, t.word.size(), t.word) == 0 && t.word.size() <= m.size())) {
					month = k + 1;
					haveMonthName = true;
				}
			}
			if (locale_.twelveHourClock) {
				if (t.word == "am") am = true;
				if (t.word == "pm") pm = true;
			}
		}
	}
	bool europe = locale_.dateStyle != LocaleSettings::US;
	if (haveMonthName) {
		for (auto& v : dateNums) {
			if (v.first > 31) { year = v.first; yearDigits = v.second; }
			else day = v.first;
		}
		haveDate = true;
	} else if (dateNums.size() >= 3) {
		long long a = dateNums[0].first, b = dateNums[1].first;
		if (europe) { day = a; month = b; }
		else { month = a; day = b; }
		year = dateNums[2].first;
		yearDigits = dateNums[2].second;
		haveDate = true;
	} else if (dateNums.size() == 2) {
		if (europe) { day = dateNums[0].first; month = dateNums[1].first; }
		else { month = dateNums[0].first; day = dateNums[1].first; }
		haveDate = true;
	} else if (dateNums.size() == 1 && hour < 0) {
		return 0;
	}
	if (haveDate && yearDigits == 2) year += year < 50 ? 2000 : 1900;
	if (!haveDate && hour < 0) return 0;
	if (hour < 0) hour = 0;
	if (pm && hour < 12) hour += 12;
	if (am && hour == 12) hour = 0;
	if (month < 1 || day < 1) return 0;
	if (locale_.strictDateFields && (month > 12 || day > 31)) return 0;
	*ok = true;
	return joinDate(year, month, day, hour * 3600 + minute * 60 + second);
}

} // namespace as
