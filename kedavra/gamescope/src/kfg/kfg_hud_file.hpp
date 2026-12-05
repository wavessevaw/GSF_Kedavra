// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#include <memory>
#include <sys/stat.h>

// The Lite producer never rewrites an existing inode: it atomically replaces
// a changed image and touches an unchanged image. Keep the successful file
// open so its inode cannot be reused by an intervening replacement.
using KfgHudFile = std::unique_ptr<FILE, decltype(&std::fclose)>;
inline bool KfgHudSameFile(const struct stat &a, const struct stat &b)
{
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size;
}
