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

/*
 * Print markup's pinned property list for tools/ledger/gen-ledger.py, one record per line, tab-separated:
 *
 *   P  name  source  logical-group  kind  alias-target  grammar
 *   T  name  scope-property  grammar
 *   S  shortname  property-count  title
 *
 * kind is longhand, shorthand or alias; an empty field is `-`. A tab or newline inside a field is printed as a
 * space. The list is read through markup's installed library, so the ledger is checked against the pin a build
 * actually links.
 */

#include <ghoti.io/markup/css/css_registry.h>
#include <stdio.h>

static void field(const char * s) {
  putchar('\t');
  if (!s || !*s) {
    putchar('-');
    return;
  }
  for (; *s; s++) {
    putchar(*s == '\t' || *s == '\n' || *s == '\r' ? ' ' : *s);
  }
}

int main(void) {
  GMARK_CSS_Registry * registry = NULL;
  if (gmark_css_registry_new(NULL, &registry) != GMARK_CSS_OK || !registry) {
    fputs("pin-dump: markup could not make its registry\n", stderr);
    return 1;
  }
  size_t count = gmark_css_registry_generated_property_count();
  for (GMARK_CSS_Property_Id id = 1; id <= count; id++) {
    GMARK_CSS_Property_Info info;
    if (!gmark_css_registry_property_info(registry, id, &info)) {
      fprintf(stderr, "pin-dump: property %u of %zu has no record\n", (unsigned)id, count);
      gmark_css_registry_free(registry);
      return 1;
    }
    const char * target = NULL;
    GMARK_CSS_Property_Info alias;
    if (info.alias_of) {
      if (!gmark_css_registry_property_info(registry, info.alias_of, &alias)) {
        fprintf(stderr, "pin-dump: the alias %s names no property\n", info.name);
        gmark_css_registry_free(registry);
        return 1;
      }
      target = alias.name;
    }
    fputs("P", stdout);
    field(info.name);
    field(info.source);
    field(info.logical_group);
    field(info.alias_of ? "alias" : info.longhand_count ? "shorthand" : "longhand");
    field(target);
    field(info.grammar);
    putchar('\n');
  }
  size_t types = gmark_css_registry_type_count();
  for (size_t i = 0; i < types; i++) {
    GMARK_CSS_Type_Info type;
    if (!gmark_css_registry_type_at(i, &type)) {
      continue;
    }
    GMARK_CSS_Property_Info scope;
    fputs("T", stdout);
    field(type.name);
    field(type.scope && gmark_css_registry_property_info(registry, type.scope, &scope) ? scope.name : NULL);
    field(type.grammar);
    putchar('\n');
  }
  // Every specification of the pin, those that define no property included: the only list that names those.
  size_t sources = gmark_css_registry_source_count();
  for (size_t i = 0; i < sources; i++) {
    GMARK_CSS_Source_Info source;
    if (!gmark_css_registry_source_at(i, &source)) {
      fprintf(stderr, "pin-dump: specification %zu of %zu has no record\n", i, sources);
      gmark_css_registry_free(registry);
      return 1;
    }
    fputs("S", stdout);
    field(source.shortname);
    printf("\t%u", (unsigned)source.property_count);
    field(source.title);
    putchar('\n');
  }
  gmark_css_registry_free(registry);
  if (fflush(stdout) != 0 || ferror(stdout)) {
    fputs("pin-dump: writing the list failed\n", stderr);
    return 1;
  }
  return 0;
}
