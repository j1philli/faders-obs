/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Fader names as Tools → Faders checks a rename (src/names.c, no OBS): at most 24 UTF-16 units
// (an emoji is two), unique ignoring case, never "Everything else", not blank. And which plan
// opens a fader past the allowance.
#include <stdio.h>
#include <string.h>
#include "names.h"

static int fails;
#define CHECK(cond)                                                      \
	do {                                                             \
		if (cond) {                                              \
			printf("PASS: %s\n", #cond);                     \
		} else {                                                 \
			printf("FAIL: %s (line %d)\n", #cond, __LINE__); \
			fails++;                                         \
		}                                                        \
	} while (0)

int main(void)
{
	const char *others[] = {"Voice", "Game", "Music"};
	CHECK(fdr_name_check("Discord", others, 3) == FDR_NAME_OK);
	CHECK(fdr_name_check("  Discord  ", others, 3) == FDR_NAME_OK); // outer spaces don't count
	CHECK(fdr_name_check("game", others, 3) == FDR_NAME_TAKEN);
	CHECK(fdr_name_check(" GAME ", others, 3) == FDR_NAME_TAKEN);
	CHECK(fdr_name_check("Everything else", others, 3) == FDR_NAME_RESERVED);
	CHECK(fdr_name_check("everything ELSE", others, 3) == FDR_NAME_RESERVED);
	CHECK(fdr_name_check("", others, 3) == FDR_NAME_EMPTY);
	CHECK(fdr_name_check("   ", others, 3) == FDR_NAME_EMPTY);
	CHECK(fdr_name_check("abcdefghijklmnopqrstuvwx", others, 3) == FDR_NAME_OK);        // 24
	CHECK(fdr_name_check("abcdefghijklmnopqrstuvwxy", others, 3) == FDR_NAME_TOO_LONG); // 25
	CHECK(fdr_name_check("abcdefghijklmnopqrstuv\xF0\x9F\x98\x80", others, 3) == FDR_NAME_OK);        // 22 + 2
	CHECK(fdr_name_check("abcdefghijklmnopqrstuvw\xF0\x9F\x98\x80", others, 3) == FDR_NAME_TOO_LONG); // 23 + 2
	CHECK(fdr_name_check("Musique \xC3\xA9t\xC3\xA9", others, 3) == FDR_NAME_OK);                     // é is one unit
	CHECK(fdr_name_check("Voice", NULL, 0) == FDR_NAME_OK);
	// 24 UTF-16 units may require all 72 UTF-8 bytes.
	char wide[3 * 24 + 1] = "";
	for (int i = 0; i < 24; i++)
		strcat(wide, "\xe5\x90\x8d");
	CHECK(fdr_name_check(wide, others, 3) == FDR_NAME_OK);
	CHECK(fdr_name_check("\u3000\u00a0", others, 3) == FDR_NAME_EMPTY);
	CHECK(fdr_name_check("\u3000abcdefghijklmnopqrstuvwx\u00a0", others, 3) == FDR_NAME_OK);
	CHECK(fdr_name_check("\ufeffEverything else\u2002", others, 3) == FDR_NAME_RESERVED);
	CHECK(fdr_name_check("\tgame", others, 3) == FDR_NAME_INVALID);
	CHECK(fdr_name_check("Everything\telse", others, 3) == FDR_NAME_INVALID);
	CHECK(fdr_name_check("\x80", others, 3) == FDR_NAME_INVALID);
	CHECK(fdr_name_check("ab\xC3", others, 3) == FDR_NAME_INVALID);
	CHECK(fdr_name_check("\xC3\x84rger", (const char *const[]){"\xC3\xA4rger"}, 1) == FDR_NAME_TAKEN);
	FILE *fixture = fopen(FDR_NAME_FIXTURE, "rb");
	CHECK(fixture != NULL);
	int pairs = 0;
	char line[512];
	while (fixture && fgets(line, sizeof(line), fixture)) {
		line[strcspn(line, "\r\n")] = 0;
		char *first = strchr(line, '\t');
		char *second = first ? strchr(first + 1, '\t') : NULL;
		CHECK(second && (line[0] == '1' || line[0] == '2'));
		if (!second)
			break;
		*second++ = 0;
		const char *other[] = {first + 1};
		CHECK(fdr_name_check(second, other, 1) == (line[0] == '1' ? FDR_NAME_TAKEN : FDR_NAME_OK));
		pairs++;
	}
	if (fixture)
		fclose(fixture);
	CHECK(pairs > 0);
	CHECK(fdr_name_units("a\xF0\x9F\x98\x80" "b") == 4);
	CHECK(strstr(fdr_name_problem_text(FDR_NAME_TOO_LONG), "24") != NULL);
	CHECK(strstr(fdr_name_problem_text(FDR_NAME_TAKEN), "already") != NULL);
	CHECK(strstr(fdr_name_problem_text(FDR_NAME_RESERVED), "Everything else") != NULL);
	CHECK(*fdr_name_problem_text(FDR_NAME_OK) == 0);
	// Free 3, Pro 4, Studio 8 (Studio replaced Partner, #37): the plan that opens the n-th fader.
	CHECK(strcmp(fdr_plan_for_faders(3), "Free") == 0);
	CHECK(strcmp(fdr_plan_for_faders(4), "Pro") == 0);
	CHECK(strcmp(fdr_plan_for_faders(5), "Studio") == 0);
	CHECK(strcmp(fdr_plan_for_faders(8), "Studio") == 0);
	CHECK(fdr_plan_for_faders(9) == NULL);
	printf("%d failed\n", fails);
	return fails ? 1 : 0;
}
