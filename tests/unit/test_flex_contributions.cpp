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


// The intrinsic widths of flex containers that are rows, compared with what both pinned browsers make of them.

#include "table_pages.h"

using namespace table_pages;

namespace {

const char * const kSheet =
    "body{margin:0;font:10px/10px Ahem}.t{width:300px;margin:0 0 4px}table{border-spacing:0;box-sizing:content-box}"
    "td{padding:0;vertical-align:top}s{display:inline-block;width:10px;height:10px;text-decoration:none}";

} // namespace

// What each item gives: by its flexibility, its width, its flex-basis and its limits, in rows of one line and of several.
TEST(FlexContributions, Rows) { compare_file("tests/data/flex/contributions.txt", kSheet, false, 1204); }

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
