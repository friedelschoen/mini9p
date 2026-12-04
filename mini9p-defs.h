#pragma once

#define MIN_MSG_SIZE 217 /* walk */

#define MIN(a, b)     ((a) < (b) ? (a) : (b))
#define MAX(a, b)     ((a) > (b) ? (a) : (b))
#define OPEN_MODE(m)  ((m) & 0x03)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))

#define SERVER_VERSION "9P2000"
#define MAXWELEM       16
#define NOFID          ((uint32_t) ~0)
#define M9P_UID        "none"
#define M9P_GID        "none"
#define M9P_MUID       "none"

enum {
	M9P_TVersion = 100,
	M9P_RVersion,
	M9P_TAuth = 102,
	M9P_RAuth,
	M9P_TAttach = 104,
	M9P_RAttach,
	M9P_TError = 106, /* illegal */
	M9P_RError,
	M9P_TFlush = 108,
	M9P_RFlush,
	M9P_TWalk = 110,
	M9P_RWalk,
	M9P_TOpen = 112,
	M9P_ROpen,
	M9P_TCreate = 114,
	M9P_RCreate,
	M9P_TRead = 116,
	M9P_RRead,
	M9P_TWrite = 118,
	M9P_RWrite,
	M9P_TClunk = 120,
	M9P_RClunk,
	M9P_TRemove = 122,
	M9P_RRemove,
	M9P_TStat = 124,
	M9P_RStat,
	M9P_TWStat = 126,
	M9P_RWStat
};
