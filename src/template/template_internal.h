/*
 * Copyright (C) 2025-2026 bwaaa.space
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef BEAKER_TEMPLATE_INTERNAL_H
#define BEAKER_TEMPLATE_INTERNAL_H

#include "beaker.h"
#include <stdbool.h>

typedef enum {
  CONDITION_NONE,
  CONDITION_TRUTHY,
  CONDITION_EXISTS,
  CONDITION_EQUAL,
  CONDITION_NOT_EQUAL,
} ConditionType;

typedef struct {
  ConditionType type;
  char var_name[MAX_KEY_LEN];
  char compare_value[MAX_VALUE_LEN];
  int compare_index;
  bool negate;
} Condition;

#endif
