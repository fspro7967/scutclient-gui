#include "tracelog.h"
#include "platform.h"
// 默认日志最大100KB大小
#define MAXFILELEN 102400
char logtime[20];
FILE *logfile;
LOGLEVEL cloglev = INF;
int log_to_file = 1;

const static char *LogLevelText[] =
		{ "NONE", "ERROR", "INF", "DEBUG", "TRACE" };
const static char *LogTypeText[] =
		{ "ALL", "INIT", "8021X", "DRCOM" };

static unsigned long get_file_size(const char *path) {
	unsigned long filesize = -1;
	struct stat statbuff;
	if (stat(path, &statbuff) < 0) {
		return filesize;
	} else {
		filesize = statbuff.st_size;
	}
	return filesize;
}

/*
 *获取时间
 * */
static void settime() {
	time_t timer = time(NULL);
	strftime(logtime, 20, "%Y-%m-%d %H:%M:%S", localtime(&timer));
}

static int initlog(LOGTYPE logtype, LOGLEVEL loglevel) {
	//获取日志时间
	settime();
	if (!log_to_file) {
		printf("[%s][%-5s][%-3s]:[", logtime, LogTypeText[logtype], LogLevelText[loglevel]);
		return 0;
	}

	// 判定是否大于指定的大小，进行重命名为备份文件
	// 轮转失败（如文件属于 root）后不再重试，避免每行日志都失败一次
	const char *filepath = plat_log_path();
	static int rotate_failed = 0;
	if (!rotate_failed && get_file_size(filepath) > MAXFILELEN) {
		char backup[MAXFILEPATH + 16];
		snprintf(backup, sizeof(backup), "%s.backup.log", filepath);
		if (plat_rename_replace(filepath, backup) != 0)
			rotate_failed = 1;
	}

	if ((logfile = fopen(filepath, "a+")) == NULL) {
		/* 日志文件不可写（如被 root 创建）时只警告一次，仍输出到 stdout */
		static int warned = 0;
		if (!warned) {
			warned = 1;
			perror("Unable to open log file");
		}
	} else {
		//写入日志级别，日志时间
		fprintf(logfile, "[%s][%-5s][%-3s]:[", logtime, LogTypeText[logtype], LogLevelText[loglevel]);
	}
	printf("[%s][%-5s][%-3s]:[", logtime, LogTypeText[logtype], LogLevelText[loglevel]);
	return 0;
}

/*
 *日志写入
 * */
int LogWrite(LOGTYPE logtype, LOGLEVEL loglevel, char *format, ...) {
	va_list args;

	if (loglevel > cloglev)
		return 0;
	//初始化日志
	initlog(logtype, loglevel);
	//打印日志信息
	if (logfile) {
		va_start(args, format);
		vfprintf(logfile, format, args);
		va_end(args);
	}
	va_start(args, format);
	vprintf(format, args);
	va_end(args);
	printf("]\n");
	/* 被 GUI 通过管道读取时日志要实时到达。不用行缓冲：Windows 不支持 */
	fflush(stdout);
	if (logfile) {
		fprintf(logfile, "]\n");
		//文件刷出
		fflush(logfile);
		//日志关闭
		fclose(logfile);
		logfile = NULL;
	}
	return 0;
}
