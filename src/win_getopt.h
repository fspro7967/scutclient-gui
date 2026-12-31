/* File: win_getopt.h
 * ------------
 * MSVC 没有 getopt_long，这里只实现本项目用到的部分：
 * 短选项（可合并书写、可带参数）、长选项（--name value 与 --name=value）、可选参数
 */
#ifndef WIN_GETOPT_H_
#define WIN_GETOPT_H_

#ifdef __cplusplus
extern "C" {
#endif

#define no_argument 0
#define required_argument 1
#define optional_argument 2

struct option {
	const char *name;
	int has_arg;
	int *flag; /* 不支持，须为 NULL */
	int val;
};

extern char *optarg;
extern int optind;

int getopt_long(int argc, char *const argv[], const char *shortopts,
		const struct option *longopts, int *longindex);

#ifdef __cplusplus
}
#endif
#endif /* WIN_GETOPT_H_ */
