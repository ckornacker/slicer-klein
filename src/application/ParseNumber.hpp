// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <charconv>
#ifdef KLEIN_USE_ASCII_STRTOD
#include <glib.h>
#include <cerrno>
#include <cmath>
#include <limits>
#endif

namespace SlicerKlein::App {
template<class T> std::from_chars_result parse_number(const char* first, const char* last, T& value)
{ return std::from_chars(first, last, value); }

#ifdef KLEIN_USE_ASCII_STRTOD
// Older libc++ lacks floating-point from_chars. The XML attribute or G-code
// line must end at a NUL or a delimiter that stops g_ascii_strtod.
inline std::from_chars_result parse_number(const char* first, const char* last, float& value)
{
    if (first == last || *first == '+' || g_ascii_isspace(*first))
        return {first, std::errc::invalid_argument};
    // In a move like Y0X10 the X starts a new axis. strtod accepts hex.
    auto digits = first + (*first == '-');
    if (last - digits >= 2 && digits[0] == '0' && (digits[1] == 'X' || digits[1] == 'x')) {
        value = 0;
        return {digits + 1, {}};
    }
    char* end   = nullptr;
    errno       = 0;
    auto parsed = g_ascii_strtod(first, &end);
    if (end == first || end > last)
        return {first, std::errc::invalid_argument};
    if (errno == ERANGE || !std::isfinite(parsed) || std::abs(parsed) > std::numeric_limits<float>::max() ||
        (parsed != 0 && float(parsed) == 0))
        return {end, std::errc::result_out_of_range};
    value = float(parsed);
    return {end, {}};
}
#endif
} // namespace SlicerKlein::App
