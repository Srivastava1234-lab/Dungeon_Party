#include "MatchTime.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

void useTestTimeZone(const char* zone) {
#ifdef _WIN32
    _putenv_s("TZ", zone);
    _tzset();
#else
    setenv("TZ", zone, 1);
    tzset();
#endif
}

void expect(const std::string& utc, const std::string& expected) {
    const auto actual = localMatchTime(utc);
    if (actual != expected)
        throw std::runtime_error(utc + ": expected " + expected + ", got " + actual);
}

int main() {
    useTestTimeZone("UTC0");
    expect("2026-12-02T07:41:30Z", "2026-12-02 07:41");
    useTestTimeZone("JST-9");
    expect("2026-12-31T23:30:00Z", "2027-01-01 08:30");
    useTestTimeZone("EST5EDT");
    expect("2026-01-01T02:30:00Z", "2025-12-31 21:30");
    expect("2026-07-01T12:00:00Z", "2026-07-01 08:00");
    expect("2026-03-08T06:59:00Z", "2026-03-08 01:59");
    expect("2026-03-08T07:00:00Z", "2026-03-08 03:00");
    expect("", "Unknown time");
    expect("not a date", "Unknown time");
    expect("2026-02-30T12:00:00Z", "Unknown time");
    expect("2026-12-02T07:41:30", "Unknown time");
    expect("2026-12-02T07:41:30Zjunk", "Unknown time");
    std::cout << "Local match times passed\n";
}
