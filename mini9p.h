/* SPDX-License-Identifier: Zlib */
/* Copyright (c) 2026 Friedel Schön */
#pragma once

/**
 * @file mini9p.h
 * @brief Allocation-free 9P2000 server for virtual file systems.
 *
 * The library processes requests synchronously and emits responses through
 * an application-provided transport callback. It performs no transport I/O
 * itself. The application owns the server context, response buffer and all
 * file system nodes.
 */

#include <stdint.h>

/**
 * @defgroup m9p_misc_group Miscellaneous Definitions
 * @{
 */

/**
 * Capacity of a node name, including its terminating null byte.
 *
 * May be overridden at compile time. The maximum name length is one byte
 * less than this value.
 */
#ifndef M9P_NAME_MAX
#	define M9P_NAME_MAX 16
#endif

/** Maximum number of simultaneously allocated fids per server context. */
#ifndef M9P_FID_MAX
#	define M9P_FID_MAX 16
#endif

/**
 * 9P QID type flags.
 *
 * These values describe the type of a file in its QID. The append-only and
 * exclusive-use flags describe protocol attributes; their presence does not
 * by itself guarantee that the server implements the corresponding policy.
 */
enum m9p_qid_type {
	M9P_QDIR = 0x80,    /**< Directory. */
	M9P_QAPPEND = 0x40, /**< Append-only file. */
	M9P_QEXCL = 0x20,   /**< Exclusive-use file. */
	M9P_QFILE = 0x00    /**< Regular file without additional type flags. */
};

/**
 * 9P file open modes and flags.
 *
 * The two least significant bits specify the access mode.
 * M9P_OTrunc may be combined with any access mode, provided
 * that the file permits writing.
 *
 * M9P_OClosed represents an unopened fid and is an internal
 * state value, not a valid protocol-level open mode.
 */
enum m9p_open_mode {
	M9P_OEAD = 0,      /**< Open for reading. */
	M9P_OWRITE,        /**< Open for writing. */
	M9P_ORDWR,         /**< Open for reading and writing. */
	M9P_OEXEC,         /**< Open for execution. */
	M9P_OTRUNC = 0x10, /**< Truncate the file upon opening. */
	M9P_OCLOSED = 0xff /**< Fid has not been opened. */
};

/** @} */

/**
 * @defgroup m9p_server_group Server State
 * @{
 */

/**
 * Transport output callback.
 *
 * @param message  Encoded 9P response, including the message header.
 * @param size     Number of bytes in message.
 * @param userdata Opaque pointer stored in m9p_ctx::userdata.
 *
 * @return Application-defined transport status.
 *
 * The callback is invoked synchronously while processing a request. The
 * message buffer is owned by the application and reused by the server.
 * The callback must consume or copy the bytes before returning.
 *
 * The current m9p_feed() interface does not propagate transport errors to
 * its caller. Applications should track transport failures separately.
 */
typedef int (*m9p_send_t)(uint8_t *message, uint32_t size, void *userdata);

/**
 * Optional timestamp callback.
 *
 * @param userdata Opaque pointer stored in m9p_ctx::userdata.
 * @return Seconds since the Unix epoch, represented as an unsigned 32-bit value.
 *
 * Used to obtain file access and modification timestamps. If no callback
 * is configured, the server uses zero as its timestamp.
 */
typedef uint32_t (*m9p_time_t)(void *userdata);

/**
 * A client-side file identifier (fid).
 *
 * Multiple fids may refer to the same node. Each fid maintains its own open
 * state and may carry application-specific data.
 *
 * Fids are stored in a compact, sorted array. Allocating or releasing another
 * fid may move entries in this array. Applications must not retain pointers
 * to fid entries between callbacks.
 */
struct m9p_fid {
	struct m9p_node *node; /**< Node referenced by this fid. */
	uint32_t fid;          /**< File identifier supplied by the client. */
	uint8_t open;          /**< Current open mode or closed state. */

	void *userdata; /**< Application-specific data associated with this fid. */
};

/**
 * 9P server context.
 *
 * Applications should initialize this structure with m9p_init() and configure
 * the optional timestamp callback and user data afterwards. Members marked
 * private are maintained by the library.
 *
 * The context holds both the exported file system and the state of a single
 * client session. It requires no dynamic allocation.
 *
 * Calls operating on the same context must be serialized by the application.
 * Compile-time configuration values must be consistent across the library
 * and all translation units using this structure.
 */
struct m9p {
	uint64_t path_head;    /**< @private Next QID path to allocate. */
	struct m9p_node *root; /**< @private Root of the exported file system. */

	m9p_send_t send;   /**< @private Transport output callback. */
	m9p_time_t time;   /**< @private Optional timestamp callback. */
	void *userdata;    /**< @private Opaque application data passed to transport and time callbacks. */
	uint8_t *buf;      /**< @private Caller-owned response buffer. */
	uint32_t buf_size; /**< @private Physical capacity of the response buffer. */

	uint32_t max_size; /**< @private Maximum negotiated message size (msize). */

	struct m9p_fid fids[M9P_FID_MAX]; /**< @private Active fids, sorted by identifier. */
	uint32_t fid_size;                /**< @private Number of active fid entries. */
};

/** @} */

/**
 * @defgroup m9p_vfs_group Virtual File System
 * @{
 */

/**
 * Operations provided by a virtual file.
 *
 * Callbacks are invoked synchronously while processing client requests.
 * Each callback returns NULL on success or a null-terminated error string
 * on failure. Error strings are used in 9P Rerror responses and must remain
 * valid until the library has encoded the response.
 *
 * The open and clunk callbacks are optional. Missing read or write callbacks
 * indicate that the corresponding operation is not supported.
 *
 * The application owns this structure and must keep it alive for as long
 * as any node references it. A single operation table may be shared by
 * multiple nodes.
 */
struct m9p_node_api {
	/**
	 * Open a fid.
	 *
	 * @param fid   Fid being opened.
	 * @param mode Requested 9P open mode, including any mode flags.
	 * @return NULL on success, or an error string on failure.
	 *
	 * Applications may initialize per-fid state through fid->userdata.
	 */
	const char *(*open)(struct m9p_fid *fid, uint8_t mode);

	/**
	 * Release application-specific state associated with a fid.
	 *
	 * @param fid Fid being clunked.
	 * @return NULL on success, or an error string on failure.
	 *
	 * A clunk releases a client reference, not the underlying node. It may
	 * also occur for a fid that has never been opened. Any application-owned
	 * per-fid resources should be released here.
	 */
	const char *(*clunk)(struct m9p_fid *fid);

	/**
	 * Read data from a virtual file.
	 *
	 * @param fid     Fid identifying the file.
	 * @param offset Byte offset requested by the client.
	 * @param count  Maximum number of bytes that may be returned.
	 * @param data   Destination buffer with room for count bytes.
	 * @param read   Number of bytes actually produced.
	 * @return NULL on success, or an error string on failure.
	 *
	 * The callback must not write more than @p count bytes and must set
	 * @p read on success. A zero-byte result indicates end of file for
	 * ordinary file reads. The offset is interpreted by the application.
	 *
	 * The destination buffer is only valid for the duration of this call.
	 */
	const char *(*read)(struct m9p_fid *fid, uint64_t offset, uint32_t count, uint8_t *data, uint32_t *read);

	/**
	 * Write data to a virtual file.
	 *
	 * @param fid      Fid identifying the file.
	 * @param offset  Byte offset requested by the client.
	 * @param data    Bytes supplied by the client.
	 * @param count   Number of bytes available in data.
	 * @param written Number of bytes actually accepted.
	 * @return NULL on success, or an error string on failure.
	 *
	 * The callback may accept fewer than @p count bytes and must set
	 * @p written on success. The input is not necessarily a null-terminated
	 * string. The application determines how offsets and data are interpreted.
	 *
	 * The input buffer is borrowed and must not be retained after the call.
	 * Use m9p_set_modify() when the operation changes the file's contents
	 * or observable state.
	 */
	const char *(*write)(struct m9p_fid *fid, uint64_t offset, uint8_t *data, uint32_t count, uint32_t *written);
};

/**
 * A node in the virtual file system.
 *
 * Nodes form an intrusive tree with alphabetically ordered sibling lists.
 * Applications register nodes using m9p_mkdir() or m9p_create(). The library
 * does not allocate or copy node objects; each object must remain at a stable
 * address for as long as it is registered or referenced by a fid.
 *
 * File contents and device state are maintained by the application rather
 * than stored in this structure. The QID identifies the node independently
 * of any client fid.
 */
struct m9p_node {
	struct m9p *ctx;          /**< @private Owning server context. */
	struct m9p_node *parent;  /**< @private Parent directory, or NULL for root. */
	struct m9p_node *child;   /**< @private First child of a directory. */
	struct m9p_node *sibling; /**< @private Next sibling in alphabetical order. */

	char name[M9P_NAME_MAX]; /**< Null-terminated node name. */
	uint32_t perm;           /**< File permission bits. */
	uint8_t type;            /**< QID type flags (see m9p_qid_type). */
	uint32_t version;        /**< @private Current QID version. */
	uint64_t path;           /**< @private QID path identifying this node. */

	uint8_t version_incr;  /**< @private Whether the next modification must increment the QID version. */
	uint32_t atime, mtime; /**< Access and modification times, in Unix epoch seconds. */

	const struct m9p_node_api *api; /**< @private Operation table associated with this node. */
};

/** @} */

/**
 * @addtogroup m9p_server_group
 * @{
 */

/**
 * Initialize a 9P server context.
 *
 * @param ctx      Server context to initialize.
 * @param send     Callback used to emit encoded responses.
 * @param time     Callback used to fetch current time.
 * @param buf      Caller-owned response buffer.
 * @param buf_size Capacity of the response buffer in bytes.
 * @return Zero on success, or a negative errno value on failure.
 *
 * The context and response buffer must remain alive for as long as the
 * server is used. Initialization clears the context, including its file
 * system and fid table, and performs no transport I/O.
 *
 * The timestamp callback and application user data may be assigned through
 * ctx->time and ctx->userdata after initialization.
 *
 * Initialization is not a resource cleanup operation. Applications must
 * release any resources associated with a previous session before reusing
 * its context.
 */
int m9p_init(struct m9p *ctx, m9p_send_t send, m9p_time_t time, unsigned char *buf, uint32_t buf_size);

/**
 * Process one 9P request from received transport data.
 *
 * @param ctx  Server context.
 * @param buf  Received bytes, beginning at a 9P message boundary.
 * @param size Number of bytes available in buf.
 * @return Number of bytes consumed, or zero if more input is required for
 *         a well-formed but incomplete message.
 *
 * At most one message is processed per call. The application must retain
 * incomplete input and call this function again when more bytes arrive.
 * If the input contains multiple messages, the application must advance
 * by the returned byte count and feed the remaining data separately.
 *
 * File operations and response callbacks are invoked synchronously.
 * Protocol-level errors are reported through Rerror responses rather than
 * through the return value. The input buffer must not overlap the response
 * buffer configured by m9p_init().
 *
 * The transport must reject invalid frame lengths and enforce its receive
 * buffer capacity. This interface has no separate fatal framing-error result.
 */
uint32_t m9p_feed(struct m9p *ctx, uint8_t *buf, uint32_t size);

/** @} */

/**
 * @addtogroup m9p_vfs_group
 * @{
 */

/**
 * Register a virtual directory.
 *
 * @param ctx  Server context owning the directory.
 * @param dir  Parent directory, or NULL when registering the root directory.
 * @param name Null-terminated directory name.
 * @param perm File permission bits, for example 0555.
 * @param dest Caller-owned node object to initialize.
 * @return Zero on success, or a negative errno value on failure.
 *
 * Register exactly one root directory before attaching clients. Subsequent
 * nodes should be registered beneath an existing directory in the same context.
 * Names must be nonempty, fit in M9P_NAME_MAX bytes including the terminator,
 * and must not contain a slash or be equal to "." or "..".
 *
 * Directory contents are generated by the library from the registered child
 * nodes. No application operation table is needed. The destination must not
 * already be registered and must remain alive while in use.
 */
int m9p_mkdir(struct m9p *ctx, struct m9p_node *dir, const char *name, uint32_t perm, struct m9p_node *dest);

/**
 * Register a virtual file.
 *
 * @param ctx  Server context owning the file.
 * @param dir  Existing parent directory in the same context.
 * @param name Null-terminated file name.
 * @param perm File permission bits, for example 0444 or 0666.
 * @param api  Application-provided file operation table.
 * @param dest Caller-owned node object to initialize.
 * @return Zero on success, or a negative errno value on failure.
 *
 * The file has no library-managed content buffer. Its behavior is defined
 * by @p api. The application must keep both the operation table and the
 * destination node alive for as long as the file is registered.
 *
 * The same naming and destination requirements as m9p_mkdir() apply.
 * This function registers a file locally; it does not implement the client
 * Tcreate operation.
 */
int m9p_mkfile(struct m9p *ctx, struct m9p_node *dir, const char *name, uint32_t perm, const struct m9p_node_api *api, struct m9p_node *dest);

/**
 * Mark a virtual file or directory as modified.
 *
 * @param ctx  Server context owning the node.
 * @param node Node whose observable state has changed.
 *
 * Updates the modification timestamp using the configured time callback.
 * The QID version is incremented if the previous version has been encoded
 * for a client. Further modifications are coalesced until the QID is encoded
 * again.
 *
 * This function does not modify the application-owned file contents or
 * device state itself.
 */
void m9p_modified(struct m9p *ctx, struct m9p_node *node);

/** @} */
