/* SPDX-License-Identifier: Zlib */
/* Copyright (c) 2026 Friedel Schön */
#pragma once

/**
 * @file mini9p.h
 * @brief Allocation-free 9P2000 server for virtual file systems.
 *
 * The library dispatches 9P requests and emits responses through an
 * application-provided transport callback. File operations may respond
 * immediately or defer completion until a later call to a response function.
 * No threads, dynamic allocation or transport I/O are provided by the library.
 * The application owns the server context, response buffer and all file
 * system nodes, and serializes access to each server context.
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

/** Maximum number of simultaneously allocated tags per server context. */
#ifndef M9P_TAG_MAX
#	define M9P_TAG_MAX 32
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
 * M9P_OTRUNC may be combined with any access mode, provided
 * that the file permits writing.
 *
 * M9P_OCLOSED represents an unopened fid and is an internal
 * state value, not a valid protocol-level open mode.
 */
enum m9p_open_mode {
	M9P_OREAD = 0,       /**< Open for reading. */
	M9P_OWRITE,          /**< Open for writing. */
	M9P_ORDWR,           /**< Open for reading and writing. */
	M9P_OEXEC,           /**< Open for execution. */
	M9P_OTRUNC = 0x10,   /**< Truncate the file upon opening. */
	M9P_OCLUNKED = 0xfe, /**< Fid was opened and is clunked. */
	M9P_OCLOSED = 0xff   /**< Fid has not been opened. */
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
 * @param userdata Opaque pointer supplied to m9p_init().
 *
 * Invoked synchronously by the library when emitting a response, including
 * when a deferred request is completed outside m9p_feed(). The message
 * buffer is reused and must be consumed or copied before returning.
 *
 * The callback must accept the complete message and preserve response order.
 * It has no return value and cannot report backpressure to the library.
 * The application must handle transport buffering and failures itself.
 * Do not reenter the same server context from this callback.
 */
typedef void (*m9p_send_t)(uint8_t *message, uint32_t size, void *userdata);

/**
 * Optional timestamp callback.
 *
 * @param userdata Opaque pointer stored in m9p::userdata.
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
 * Fids occupy fixed slots in the server context. Allocating another fid
 * does not move existing entries. A pointer is valid only for the lifetime
 * of that fid; a released slot may be reused. Applications must coordinate
 * deferred operations with clunk and session teardown.
 */
struct m9p_fid {
	struct m9p *ctx;       /**< @private Owning context, or NULL for a free slot. */
	struct m9p_node *node; /**< Node referenced by this fid. */
	uint32_t fid;          /**< File identifier supplied by the client. */
	uint8_t open;          /**< Current open mode or closed state. */
	uint8_t refcnt;        /**< Reference count. */

	void *userdata; /**< Application-specific data associated with this fid. */
};

/**
 * An outstanding 9P request.
 *
 * A tag occupies a fixed slot until the request is completed. A file
 * operation may retain its tag pointer after returning from the callback.
 * Complete the request exactly once with the appropriate m9p_r*() function.
 * The pointer must not be used after completion, since its slot may be reused.
 *
 * A flush requests cancellation but does not itself complete the original
 * operation. The application still completes that operation normally or
 * with m9p_rerror().
 */
struct m9p_tag {
	struct m9p *ctx;              /**< @private Owning context, or NULL for a free slot. */
	struct m9p_fid *fid;          /**< Fid associated with the request, if any. */
	struct m9p_tag *flush_target; /**< @private Request awaited by a Tflush. */

	uint16_t tag;    /**< Request tag supplied by the client. */
	uint8_t type;    /**< @private 9P request message type. */
	uint8_t flushed; /**< @private Whether cancellation has been requested. */

	void *userdata; /**< Application-specific data associated with this tag. */
};

/**
 * Metadata used to encode a 9P stat record.
 *
 * The library initializes the structure from the node before invoking the
 * optional m9p_node_api::stat callback. The callback may customize metadata
 * for the current response. The structure is temporary and must not be
 * retained. Strings must remain valid until the record has been encoded.
 */
struct m9p_stat {
	struct m9p_node *node; /**< Node from which the QID is encoded. */
	uint16_t type;         /**< Server-defined file type. */
	uint16_t dev;          /**< Server-defined device identifier. */
	uint32_t perm;         /**< File mode, including 9P mode flags. */
	uint32_t atime;        /**< Last access time, in Unix epoch seconds. */
	uint32_t mtime;        /**< Last modification time, in Unix epoch seconds. */
	uint64_t length;       /**< File length in bytes. */
	const char *name;      /**< File name. */
	const char *uid;       /**< Owner name. */
	const char *gid;       /**< Group name. */
	const char *muid;      /**< Last modifier name. */
};

/**
 * 9P server context.
 *
 * Applications initialize this structure with m9p_init(), supplying the
 * transport callback, optional timestamp callback and user data. Members
 * marked private are maintained by the library.
 *
 * The context holds both the exported file system and the state of a single
 * client session. It requires no dynamic allocation.
 *
 * Calls operating on the same context, including deferred response functions,
 * must be serialized by the application. In particular, interrupt handlers
 * must not complete requests concurrently with m9p_feed().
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

	uint32_t msize; /**< @private Maximum negotiated message size (msize). */

	struct m9p_tag tags[M9P_TAG_MAX]; /**< @private Active tags. */
	struct m9p_fid fids[M9P_FID_MAX]; /**< @private Active fids. */
};

/** @} */

/**
 * @defgroup m9p_vfs_group Virtual File System
 * @{
 */

/**
 * Operations provided by a virtual file.
 *
 * The library invokes callbacks during request dispatch. Open, clunk, read
 * and write callbacks complete their request using a matching response
 * function or m9p_rerror(), either immediately or at a later time.
 * Returning from a callback without responding leaves the request pending.
 * Each request must be completed exactly once.
 *
 * Open and clunk are optional and have default library implementations.
 * Missing read or write callbacks indicate unsupported operations. Flush
 * and stat are optional; stat is synchronous.
 *
 * The application owns this structure and must keep it alive for as long
 * as any node references it. A single operation table may be shared by
 * multiple nodes.
 */
struct m9p_node_api {
	/**
	 * Open a fid.
	 *
	 * @param tag  Outstanding open request; tag->fid identifies the file.
	 * @param mode Requested 9P open mode, including flags.
	 *
	 * Complete with m9p_ropen() or m9p_rerror(). Applications may initialize
	 * per-fid state through tag->fid->userdata.
	 */
	void (*open)(struct m9p_tag *tag, uint8_t mode);

	/**
	 * Release application-specific state associated with a fid.
	 *
	 * @param tag Outstanding clunk request.
	 *
	 * A clunk releases a client reference, not the underlying node. It may
	 * also occur for an unopened fid. Coordinate any outstanding operations
	 * and release application-owned per-fid resources before completing
	 * the request with m9p_rclunk() or reporting an error with m9p_rerror().
	 */
	void (*clunk)(struct m9p_tag *tag);

	/**
	 * Read data from a virtual file.
	 *
	 * @param tag    Outstanding read request.
	 * @param offset Byte offset requested by the client.
	 * @param count  Maximum number of bytes requested by the client.
	 *
	 * Complete with m9p_rread() or m9p_rerror(). The response must not exceed
	 * count or the negotiated message size minus the 11-byte Rread header.
	 * A zero-byte response indicates EOF, not a temporarily empty stream.
	 * A streaming backend may defer completion until data becomes available.
	 * The application determines how offsets are interpreted.
	 */
	void (*read)(struct m9p_tag *tag, uint64_t offset, uint32_t count);

	/**
	 * Write data to a virtual file.
	 *
	 * @param tag    Outstanding write request.
	 * @param offset Byte offset requested by the client.
	 * @param data   Borrowed input bytes, not necessarily null-terminated.
	 * @param count  Number of bytes available in data.
	 *
	 * Complete with m9p_rwrite() or m9p_rerror(). A successful response may
	 * acknowledge fewer than count bytes. Copy any input needed after this
	 * callback returns into application-owned storage before returning.
	 * Use m9p_modified() when the file's observable state changes.
	 */
	void (*write)(struct m9p_tag *tag, uint64_t offset, uint8_t *data, uint32_t count);

	/**
	 * Request cancellation of an outstanding file operation.
	 *
	 * @param tag Original request being flushed, not the Tflush request.
	 *
	 * The backend may stop the operation, return a partial result, or let
	 * it finish if cancellation is not possible. It must still complete the
	 * original request exactly once, using its normal response function or
	 * m9p_rerror() (for example, with "interrupted"). Completion may occur
	 * inside this callback or later, once hardware and buffers are safe.
	 *
	 * The library defers Rflush until the original request is completed
	 * and emits its response before the corresponding Rflush. The backend
	 * must not call m9p_rflush() on the original request. If no flush callback
	 * is installed, the original operation is allowed to complete normally.
	 */
	void (*flush)(struct m9p_tag *tag);

	/**
	 * Customize metadata for a stat response or directory entry.
	 *
	 * @param stat Temporary metadata initialized from the node.
	 *
	 * This callback is synchronous and may override metadata fields before
	 * encoding. It does not own the structure and must not retain its pointer
	 * or call a response function. Any replacement strings must remain valid
	 * until encoding completes.
	 */
	void (*stat)(struct m9p_stat *stat);
};

/**
 * A node in the virtual file system.
 *
 * Nodes form an intrusive tree with alphabetically ordered sibling lists.
 * Applications register nodes using m9p_mkdir() or m9p_mkfile(). The library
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
	uint8_t version_incr;    /**< @private Whether the next modification must increment the QID version. */
	uint32_t version;        /**< Current QID version. */
	uint32_t atime, mtime;   /**< Access and modification times, in Unix epoch seconds. */
	uint64_t path;           /**< QID path identifying this node. */
	uint8_t refcnt;          /**< Reference counter. */

	const struct m9p_node_api *api; /**< @private Operation table associated with this node. */

	void *userdata;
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
 * @param time     Optional timestamp callback, or NULL.
 * @param userdata Opaque pointer passed to send and time callbacks.
 * @param buf      Caller-owned response buffer.
 * @param buf_size Capacity of the response buffer in bytes.
 * @return Zero on success, or a negative errno value on failure.
 *
 * The context and response buffer must remain alive for as long as the
 * server is used. Initialization clears the context, including its file
 * system, fid and tag tables, and performs no transport I/O.
 *
 * Initialization is not a resource cleanup operation. Applications must
 * finish or safely cancel all outstanding operations and release resources
 * associated with a previous session before reusing its context.
 */
int m9p_init(struct m9p *ctx, m9p_send_t send, m9p_time_t time, void *userdata, unsigned char *buf, uint32_t buf_size);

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
 * File operations are dispatched synchronously, but may defer their
 * responses. A consumed request does not imply a response was emitted.
 * Completing a request may emit multiple responses (for example, Rread
 * followed by Rflush). Protocol errors are reported through Rerror rather
 * than the return value. The input buffer must not overlap the response
 * buffer configured by m9p_init() and may be reused after dispatch.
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
int m9p_mkdir(struct m9p_node *dir, const char *name, uint32_t perm, struct m9p_node *dest);

/**
 * Register a virtual file.
 *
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
int m9p_mkfile(struct m9p_node *dir, const char *name, uint32_t perm, const struct m9p_node_api *api, struct m9p_node *dest);

/**
 * Attach a virtual directory as root.
 *
 * @param ctx  Server context owning the directory.
 * @param perm File permission bits, for example 0555.
 * @param dest Caller-owned node object to initialize.
 * @return Zero on success, or a negative errno value on failure.
 *
 * Directory contents are generated by the library from the registered child
 * nodes. No application operation table is needed. The destination must not
 * already be registered and must remain alive while in use.
 */
int m9p_mkrootdir(struct m9p *ctx, uint32_t perm, struct m9p_node *dest);

/**
 * Attach a virtual file as root.
 *
 * @param ctx  Server context owning the file.
 * @param perm File permission bits, for example 0444 or 0666.
 * @param api  Application-provided file operation table.
 * @param dest Caller-owned node object to initialize.
 * @return Zero on success, or a negative errno value on failure.
 *
 * The file has no library-managed content buffer. Its behavior is defined
 * by @p api. The application must keep both the operation table and the
 * destination node alive for as long as the file is registered.
 *
 * Using a file as FS root is not defined by the protocol, but is technically
 * not different to using a directory. Client-side behavior might differ, only
 * use it with consideration!
 */
int m9p_mkrootfile(struct m9p *ctx, uint32_t perm, const struct m9p_node_api *api, struct m9p_node *dest);

/**
 * Detach a node from the virtual file system tree.
 *
 * @param node Registered node to detach.
 * @return Zero on success, or a negative errno value on failure.
 *
 * This is a local namespace operation, not a client Tremove request.
 * It does not free the node, recursively remove children, or close fids.
 * The application must keep detached nodes and their operation tables alive
 * until no outstanding references remain.
 */
int m9p_unlink(struct m9p_node *node, int force);

/**
 * Mark a virtual file or directory as modified.
 *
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
void m9p_modified(struct m9p_node *node);

/** @} */

/**
 * @defgroup m9p_response_group Request Responses
 * @brief Complete outstanding 9P requests.
 * @{
 *
 * Response functions may be called directly from a file operation callback
 * or later to complete a deferred request. Calls on the same context must
 * be serialized. A tag must refer to a live request of the appropriate type.
 * After completion, the tag pointer is no longer valid for application use.
 *
 * Cancellation does not change the completion API: respond to the original
 * operation normally or with m9p_rerror(). The library emits any waiting
 * Rflush responses after the original response.
 */

/**
 * Complete a clunk request successfully and release its fid.
 *
 * @param tag Outstanding Tclunk request.
 *
 * Application-owned resources must have been released and outstanding
 * operations coordinated before calling this function.
 */
void m9p_rclunk(struct m9p_tag *tag);

/**
 * Complete a flush request by emitting Rflush.
 *
 * @param tag Outstanding Tflush request, not the original request.
 *
 * Normally called internally by the library. The original request must
 * have completed or no longer be able to emit a response before Rflush is
 * sent. File operation flush callbacks complete the original request instead.
 */
void m9p_rflush(struct m9p_tag *tag);

/**
 * Complete a request with an error response.
 *
 * @param tag     Outstanding request.
 * @param message Null-terminated error string, valid for this call.
 *
 * May also complete a cancelled operation, for example with "interrupted".
 */
void m9p_rerror(struct m9p_tag *tag, const char *message);

/**
 * Complete an open request successfully.
 *
 * @param tag    Outstanding Topen request.
 * @param iounit Maximum preferred I/O unit in bytes, or zero if unspecified.
 *
 * The QID is obtained from the associated fid's node.
 */
void m9p_ropen(struct m9p_tag *tag, uint32_t iounit);

/**
 * Complete a read request successfully.
 *
 * @param tag   Outstanding Tread request.
 * @param data  Bytes to return, valid until this function returns.
 * @param count Number of bytes returned.
 *
 * The count must not exceed the requested count or the negotiated message
 * size minus the 11-byte Rread header. A partial result is permitted,
 * including when cancellation has been requested. A zero count indicates EOF
 * for ordinary reads.
 */
void m9p_rread(struct m9p_tag *tag, const uint8_t *data, uint32_t count);

/**
 * Complete a write request successfully.
 *
 * @param tag   Outstanding Twrite request.
 * @param count Number of input bytes accepted.
 *
 * The count must not exceed the original write count. A partial result is
 * permitted, including when cancellation has been requested.
 */
void m9p_rwrite(struct m9p_tag *tag, uint32_t count);

/** @} */
