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
// thread that reserves `stack` bytes (a system may give more: wine gives 1 MiB at least, far under what the deep
// trees here would take if something recursed).
// What the thread runs and what it answered: the thread's own exit code is not trusted, since a thread that dies of
// its stack's overflow can end with 0 and leave the process running (wine).
template <class F> struct OnThread {
  F * body;
  UINT code; // 0 true, 1 false, 2 the thread did not come back
};

template <class F> DWORD WINAPI RunBody(LPVOID arg) {
  OnThread<F> * on = static_cast<OnThread<F> *>(arg);
  on->code = (*on->body)() ? 0 : 1;
  return 0;
}

template <class F> void ExitOnThread(size_t stack, F & body) {
  OnThread<F> on = {&body, 2};
  HANDLE thread = CreateThread(nullptr, stack, &RunBody<F>, &on, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
  if (thread) {
    WaitForSingleObject(thread, INFINITE);
  }
  ExitProcess(on.code);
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
