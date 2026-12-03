/* Jig Rack -- the version, in one place: the exe's version information (jigrack.rc), the Settings window and the
 * log. A build is "<release>.<build>": the release below, then the number of commits on its branch, which build.cmd
 * counts from git and writes to build\buildinfo.h along with the commit's ID. Only a release changes the lines
 * below (both together, and the version in jigrack.manifest to match); pull requests leave them alone.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE. */
#pragma once
#include "buildinfo.h"                  /* JR_BUILD, JR_BUILD_STR, JR_COMMIT: written by build.cmd */
#define JR_RELEASE       "2.0.0"
#define JR_RELEASE_NUM   2,0,0

#define JR_VERSION_NUM   JR_RELEASE_NUM,JR_BUILD
#define JR_VERSION_RC    JR_RELEASE "." JR_BUILD_STR
#define JR_VERSION_STR   JR_RELEASE "." JR_BUILD_STR
#define JR_VERSION_WSTR  L"" JR_VERSION_STR
#define JR_COMMIT_WSTR   L"" JR_COMMIT
