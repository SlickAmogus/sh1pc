/* PS1 build: the PC port's logging macros (pc_port/include/sh_log.h) compile to nothing. */
#ifndef SH_LOG_H
#define SH_LOG_H

#define SH_LOG(fmt, args...)
#define SH_WARN(fmt, args...)
#define SH_ERR(fmt, args...)
#define SH_DBG(fmt, args...)
#define SH_DBG_ECHO(fmt, args...)

#endif
