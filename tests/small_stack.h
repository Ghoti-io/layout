/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout.
 *
 * Ghoti.io Layout is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Layout is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

// Running code on a C stack of a chosen size, to show that what is deep does not recurse: in a child process, so
// that the stack's overflow is an answer instead of the end of the test program.

#ifndef GHOTI_IO_GLAY_TEST_SMALL_STACK_H
#define GHOTI_IO_GLAY_TEST_SMALL_STACK_H

#include <gtest/gtest.h>

#include <cstddef>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef _WIN32

// Windows has no fork(): a death test starts the program again for this one statement, which runs `body` on a
// thread that reserves `stack` bytes.
template <class F> DWORD WINAPI RunBody(LPVOID body) {
  return (*static_cast<F *>(body))() ? 0 : 1;
}

template <class F> void ExitOnThread(size_t stack, F & body) {
  HANDLE thread = CreateThread(nullptr, stack, &RunBody<F>, &body, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
  DWORD code = 2;
  if (thread) {
    WaitForSingleObject(thread, INFINITE);
    GetExitCodeThread(thread, &code);
  }
  ExitProcess(code);
}

// Run `body` in a child on a C stack of `stack` bytes; true if it answered true.
template <class F> bool RunOnSmallStack(size_t stack, F body) {
  bool ok = false;
  auto ended = [&ok](int code) {
    ok = code == 0;
    return true;
  };
  EXPECT_EXIT(ExitOnThread(stack, body), ended, "");
  return ok;
}

#else

// Run `body` in a child whose C stack is limited to `stack` bytes; true if it answered true.
template <class F> bool RunOnSmallStack(size_t stack, F body) {
  pid_t pid = fork();
  if (pid == 0) {
    struct rlimit rl;
    rl.rlim_cur = rl.rlim_max = stack;
    if (setrlimit(RLIMIT_STACK, &rl) != 0) _exit(3);
    _exit(body() ? 0 : 1);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

#endif

#endif // GHOTI_IO_GLAY_TEST_SMALL_STACK_H
