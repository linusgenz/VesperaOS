// syslog.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 15.08.26.
//
// This file is part of VesperaOS.
//
// VesperaOS is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// VesperaOS is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with VesperaOS. If not, see <https://www.gnu.org/licenses/>.

#include "syslog.h"

#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sysstd.h>
#include <time.h>
#include <unistd.h>
#include <vespera/handles.h>

#define DEFAULT_IDENT "<unknown>"
#define SYSLOG_LINE_MAX 4096

static const char* log_ident = DEFAULT_IDENT;
static int log_option = 0;
static int log_facility = LOG_USER;
static int log_mask = LOG_UPTO(LOG_DEBUG); /* everything enabled by default */
static int log_is_open = 0;
static int log_fd = -1;

static const char* priority_name(int priority) {
    switch (LOG_PRI(priority)) {
        case LOG_EMERG:   return "EMERG";
        case LOG_ALERT:   return "ALERT";
        case LOG_CRIT:    return "CRIT";
        case LOG_ERR:     return "ERR";
        case LOG_WARNING: return "WARN";
        case LOG_NOTICE:  return "NOTIC";
        case LOG_INFO:    return "INFO";
        case LOG_DEBUG:   return "DEBUG";
        default:          return "UNKWN";
    }
}

static int syslog_connect(void) {
    if (log_fd >= 0) return log_fd;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SYSLOG_SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (connect(fd, (const struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }

    log_fd = fd;
    return log_fd;
}

static int syslog_send_line(const char* buf, size_t len) {
    if (log_fd < 0 && syslog_connect() < 0) {
        return -1;
    }

    ssize_t wr = write(log_fd, buf, len);
    if (wr == (ssize_t)len) {
        return 0;
    }

    /* Reconnect once in case the daemon restarted and dropped the old stream */
    close(log_fd);
    log_fd = -1;

    if (syslog_connect() < 0) {
        return -1;
    }

    wr = write(log_fd, buf, len);
    if (wr == (ssize_t)len) {
        return 0;
    }

    close(log_fd);
    log_fd = -1;
    return -1;
}

void openlog(const char* ident, int option, int facility) {
    log_ident = ident ? ident : DEFAULT_IDENT;
    log_option = option;
    log_facility = facility;
    log_is_open = 1;

    if ((option & LOG_NDELAY) && log_fd < 0) {
        syslog_connect();
    }
}

void vsyslog(int priority, const char* format, va_list args) {
    if (!(log_mask & LOG_MASK(LOG_PRI(priority)))) return;

    if (!log_is_open) openlog(DEFAULT_IDENT, 0, LOG_USER);

    int facility = LOG_FAC(priority) ? (priority & LOG_FACMASK) : log_facility;
    (void)facility;

    struct timespec ts = {0, 0};
    sys_clock_gettime(0, (uint64_t)&ts, 0, 0, 0, 0);
    unsigned sd = (unsigned)(ts.tv_sec % 86400);

    char buf[SYSLOG_LINE_MAX];
    int pos = 0;

    if (log_option & LOG_PID) {
        int64_t rid = sys_getrid(0, 0, 0, 0, 0, 0);
        pos = snprintf(buf, sizeof(buf), "[%02u:%02u:%02u] [%-5s] [%s:%lld] ",
                       sd / 3600, (sd % 3600) / 60, sd % 60,
                       priority_name(priority), log_ident, (long long)rid);
    } else {
        pos = snprintf(buf, sizeof(buf), "[%02u:%02u:%02u] [%-5s] [%s] ",
                       sd / 3600, (sd % 3600) / 60, sd % 60,
                       priority_name(priority), log_ident);
    }
    if (pos < 0) pos = 0;
    if ((size_t)pos >= sizeof(buf)) pos = (int)sizeof(buf) - 1;

    if (format && (size_t)pos < sizeof(buf) - 1) {
        int mlen = vsnprintf(buf + pos, sizeof(buf) - (size_t)pos, format, args);
        if (mlen > 0) {
            pos += mlen;
            if ((size_t)pos >= sizeof(buf)) pos = (int)sizeof(buf) - 1;
        }
    }

    if (pos == 0 || buf[pos - 1] != '\n') {
        if ((size_t)pos < sizeof(buf) - 1) {
            buf[pos++] = '\n';
        } else {
            buf[sizeof(buf) - 2] = '\n';
            pos = (int)sizeof(buf) - 1;
        }
    }

    int delivered = (syslog_send_line(buf, (size_t)pos) == 0);
    if (!delivered || (log_option & LOG_PERROR)) {
        sys_write(HANDLE_STDERR, (uint64_t)buf, (size_t)pos, 0, 0, 0);
    }
}

void syslog(int priority, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsyslog(priority, format, args);
    va_end(args);
}

void closelog(void) {
    if (log_fd >= 0) {
        close(log_fd);
        log_fd = -1;
    }
    log_ident = DEFAULT_IDENT;
    log_option = 0;
    log_facility = LOG_USER;
    log_is_open = 0;
}

int setlogmask(int mask) {
    int old = log_mask;
    if (mask != 0) log_mask = mask;
    return old;
}
