#include "win_getopt.h"

#include <stdio.h>
#include <string.h>

char *optarg = NULL;
int optind = 1;
static const char *rest = ""; /* 合并书写的短选项里尚未处理的部分 */

static int parse_long(int argc, char *const argv[], const struct option *longopts, int *longindex) {
	const char *name = argv[optind++] + 2;
	size_t len = strcspn(name, "=");
	int i;

	for (i = 0; longopts[i].name; i++) {
		if (strlen(longopts[i].name) != len || strncmp(longopts[i].name, name, len) != 0)
			continue;
		if (name[len] == '=') {
			if (longopts[i].has_arg == no_argument) {
				fprintf(stderr, "option '--%s' doesn't allow an argument\n", longopts[i].name);
				return '?';
			}
			optarg = (char *) name + len + 1;
		} else if (longopts[i].has_arg == required_argument) {
			if (optind >= argc) {
				fprintf(stderr, "option '--%s' requires an argument\n", longopts[i].name);
				return '?';
			}
			optarg = argv[optind++];
		}
		if (longindex)
			*longindex = i;
		return longopts[i].val;
	}
	fprintf(stderr, "unrecognized option '--%s'\n", name);
	return '?';
}

int getopt_long(int argc, char *const argv[], const char *shortopts,
		const struct option *longopts, int *longindex) {
	const char *spec;
	int ch;

	optarg = NULL;
	if (!*rest) {
		if (optind >= argc || argv[optind][0] != '-' || !argv[optind][1])
			return -1;
		if (strcmp(argv[optind], "--") == 0) {
			optind++;
			return -1;
		}
		if (argv[optind][1] == '-')
			return parse_long(argc, argv, longopts, longindex);
		rest = argv[optind++] + 1;
	}

	ch = (unsigned char) *rest++;
	spec = ch == ':' ? NULL : strchr(shortopts, ch);
	if (!spec) {
		fprintf(stderr, "invalid option -- '%c'\n", ch);
		return '?';
	}
	if (spec[1] != ':')
		return ch;
	if (*rest) {
		optarg = (char *) rest;
	} else if (spec[2] != ':') {
		if (optind >= argc) {
			fprintf(stderr, "option requires an argument -- '%c'\n", ch);
			return '?';
		}
		optarg = argv[optind++];
	}
	rest = "";
	return ch;
}
