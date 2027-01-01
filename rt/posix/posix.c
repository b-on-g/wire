#define _DEFAULT_SOURCE
#include "platform.h"

#include <errno.h>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#elif defined( __wasi__ )
#include <dirent.h>
#include <unistd.h>
#else
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/eventfd.h>
#endif
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __wasi__
__asm__( ".globl __c_longjmp\n.tagtype __c_longjmp i32\n__c_longjmp:\n" );
#endif

void* wire_mem_alloc( size_t size ) {
	return malloc( size );
}

void* wire_mem_grow( void* data, size_t size ) {
	return realloc( data, size );
}

void wire_mem_free( void* data ) {
	free( data );
}

void wire_out( int stream, const char* bytes, size_t len ) {
	if( stream == 2 ) fflush( stdout );
	fwrite( bytes, 1, len, stream == 2 ? stderr : stdout );
}

_Noreturn void wire_halt( int code ) {
	if( code < 0 ) abort();
	exit( code );
}

int wire_float_format( char* chunk, int cap, double value ) {
	return snprintf( chunk, ( size_t ) cap, "%g", value );
}

double wire_float_parse( const char* bytes, const char** end ) {
	char* stop = NULL;
	double value = strtod( bytes, &stop );
	*end = stop;
	return value;
}

static struct {
	wire_val* lines;
	int64_t head;
	int64_t len;
	int64_t cap;
	int64_t kept;
	int64_t total;
	bool eof;
	wire_waiters waiters;
	wire_obj* obj;
} input;

static void stdin_calc( wire_obj* self, const wire_val* keys, const wire_val* next, wire_val* out ) {
	( void ) self;
	( void ) next;
	int64_t index = keys[ 0 ].i;
	int64_t at = index - input.total + input.len;

	if( index >= 0 && at < input.len ) {
		if( at < input.head || !input.lines[ at ].box ) {
			wire_buf reason = { 0 };
			wire_buf_lit( &reason, "Input line ", 11 );
			wire_buf_int( &reason, index );
			wire_buf_lit( &reason, " is gone", 8 );
			wire_fail( wire_buf_done( &reason ), "stdin" );
		}
		*out = wire_some_new( &wire_maybe_text_type, input.lines[ at ] );
		wire_release( &wire_text_type, input.lines[ at ] );
		input.lines[ at ].box = NULL;
		input.kept -= 1;
		while( input.head < input.len && !input.lines[ input.head ].box ) input.head += 1;
		return;
	}

	if( index < 0 || input.eof ) {
		*out = ( wire_val ){ .box = NULL };
		return;
	}

	wire_wait_on( &input.waiters );
}

static const wire_type* const stdin_keys[] = { &wire_int_type };
static const wire_member stdin_member = { "stdin", &wire_maybe_text_type, false, 1, stdin_keys, stdin_calc, 0 };
static const wire_class stdin_class = { "$wire_stdin", 0, 2, 0 };

static void stdin_ensure( void ) {
	if( !input.obj ) input.obj = wire_obj_new( &stdin_class, true );
}

wire_val wire_stdin( int64_t index ) {
	stdin_ensure();
	wire_val key = { .i = index };
	return wire_read( input.obj, &stdin_member, &key, NULL );
}

static struct {
	char* data;
	size_t len;
	size_t cap;
	size_t pos;
} inbuf;

static bool stdin_fill( void ) {
	if( inbuf.pos ) {
		memmove( inbuf.data, inbuf.data + inbuf.pos, inbuf.len - inbuf.pos );
		inbuf.len -= inbuf.pos;
		inbuf.pos = 0;
	}
	if( inbuf.cap - inbuf.len < 4096 ) {
		inbuf.cap = inbuf.cap * 2 + 65536;
		inbuf.data = wire_grow( inbuf.data, inbuf.cap );
	}
	fflush( stdout );
	while( true ) {
#ifdef _WIN32
		int got = _read( 0, inbuf.data + inbuf.len, ( unsigned ) ( inbuf.cap - inbuf.len ) );
#else
		ssize_t got = read( 0, inbuf.data + inbuf.len, inbuf.cap - inbuf.len );
		if( got < 0 && errno == EINTR ) continue;
#endif
		if( got <= 0 ) return false;
		inbuf.len += ( size_t ) got;
		return true;
	}
}

static void stdin_line( const char* bytes, size_t len ) {
	if( len && bytes[ len - 1 ] == '\r' ) len -= 1;
	if( input.len == input.cap && input.head ) {
		memmove( input.lines, input.lines + input.head, sizeof( wire_val ) * ( size_t ) ( input.len - input.head ) );
		input.len -= input.head;
		input.head = 0;
	}
	if( input.len == input.cap ) {
		input.cap = input.cap * 2 + 16;
		input.lines = wire_grow( input.lines, sizeof( wire_val ) * input.cap );
	}
	input.lines[ input.len++ ] = wire_text_raw( bytes, ( int64_t ) len );
	input.kept += 1;
	input.total += 1;
}

static void stdin_pull( void ) {
	int64_t before = input.total;

	while( true ) {
		while( inbuf.pos < inbuf.len ) {
			char* start = inbuf.data + inbuf.pos;
			char* end = memchr( start, '\n', inbuf.len - inbuf.pos );
			if( !end ) break;
			stdin_line( start, ( size_t ) ( end - start ) );
			inbuf.pos += ( size_t ) ( end - start ) + 1;
		}
		if( input.total > before ) break;
		if( stdin_fill() ) continue;
		if( inbuf.len > inbuf.pos ) {
			stdin_line( inbuf.data + inbuf.pos, inbuf.len - inbuf.pos );
			inbuf.pos = inbuf.len;
		} else {
			input.eof = true;
		}
		break;
	}

	wire_wake_all( &input.waiters );
}

#if !defined( _WIN32 ) && !defined( __wasi__ )

typedef struct wire_hop {
	_Atomic( struct wire_hop* ) next;
} wire_hop;

typedef struct {
	_Atomic( wire_hop* ) tail;
	wire_hop* head;
	wire_hop stub;
} wire_queue;

static void queue_init( wire_queue* queue ) {
	atomic_init( &queue->stub.next, NULL );
	atomic_init( &queue->tail, &queue->stub );
	queue->head = &queue->stub;
}

static void queue_push( wire_queue* queue, wire_hop* item ) {
	atomic_store_explicit( &item->next, NULL, memory_order_relaxed );
	wire_hop* prev = atomic_exchange( &queue->tail, item );
	atomic_store_explicit( &prev->next, item, memory_order_release );
}

static bool queue_busy( wire_queue* queue ) {
	return queue->head != &queue->stub || atomic_load( &queue->tail ) != &queue->stub;
}

static wire_hop* queue_pop( wire_queue* queue ) {
	wire_hop* head = queue->head;
	wire_hop* next = atomic_load_explicit( &head->next, memory_order_acquire );

	if( head == &queue->stub ) {
		if( !next ) return NULL;
		queue->head = next;
		head = next;
		next = atomic_load_explicit( &next->next, memory_order_acquire );
	}

	if( next ) {
		queue->head = next;
		return head;
	}

	if( head != atomic_load( &queue->tail ) ) return NULL;

	queue_push( queue, &queue->stub );
	next = atomic_load_explicit( &head->next, memory_order_acquire );
	if( !next ) return NULL;

	queue->head = next;
	return head;
}

typedef struct {
	int read;
	int write;
	atomic_bool armed;
} wire_wake;

static void fd_nonblock( int fd ) {
	fcntl( fd, F_SETFL, fcntl( fd, F_GETFL ) | O_NONBLOCK );
	fcntl( fd, F_SETFD, FD_CLOEXEC );
}

static void wake_init( wire_wake* wake ) {
	atomic_init( &wake->armed, false );

#ifdef __linux__
	wake->read = wake->write = eventfd( 0, EFD_NONBLOCK | EFD_CLOEXEC );
	if( wake->read < 0 ) wire_panic( "can't create eventfd" );
#else
	int fds[ 2 ];
	if( pipe( fds ) ) wire_panic( "can't create pipe" );
	fd_nonblock( fds[ 0 ] );
	fd_nonblock( fds[ 1 ] );
	wake->read = fds[ 0 ];
	wake->write = fds[ 1 ];
#endif
}

static void wake_kick( wire_wake* wake ) {
	uint64_t one = 1;
	ssize_t put = write( wake->write, &one, sizeof one );
	( void ) put;
}

static void wake_signal( wire_wake* wake ) {
	if( atomic_exchange( &wake->armed, false ) ) wake_kick( wake );
}

static void wake_drain( wire_wake* wake ) {
	uint64_t sink[ 8 ];
	while( read( wake->read, sink, sizeof sink ) > 0 ) {}
}

static void wake_close( wire_wake* wake ) {
	close( wake->read );
	if( wake->write != wake->read ) close( wake->write );
}

typedef struct wire_worker wire_worker;

typedef struct {
	int fd;
	bool busy;
	bool done;
	char* in;
	size_t in_len;
	size_t in_cap;
	char* out;
	size_t out_len;
	size_t out_pos;
	size_t out_cap;
} wire_conn;

typedef struct {
	wire_hop link;
	wire_worker* worker;
	wire_conn* conn;
	char* out;
	size_t out_len;
	size_t size;
	size_t method_len;
	size_t path_len;
	size_t body_len;
	bool keep;
	char bytes[];
} wire_msg;

struct wire_worker {
	pthread_t thread;
	wire_wake wake;
	wire_queue outbox;
	bool dirty;
	wire_slab slab;
	wire_conn** conns;
	int conns_len;
	int conns_cap;
	struct pollfd* fds;
	int fds_cap;
};

static struct {
	int listener;
	wire_msg** reqs;
	int64_t reqs_base;
	int64_t reqs_len;
	int64_t reqs_cap;
	wire_waiters waiters;
	wire_obj* obj;
	wire_wake wake;
	wire_queue inbox;
	wire_worker* workers;
	int workers_len;
	atomic_bool stop;
} net = { .listener = -1 };

static wire_msg* net_req( int64_t index ) {
	return index < net.reqs_base ? NULL : net.reqs[ index - net.reqs_base ];
}

static void net_read( const wire_val* keys, int field, wire_val* out ) {
	int64_t index = keys[ 0 ].i;
	wire_msg* msg = index >= 0 && index < net.reqs_base + net.reqs_len ? net_req( index ) : NULL;

	if( msg ) {
		size_t from = field == 0 ? 0 : field == 1 ? msg->method_len : msg->method_len + msg->path_len;
		size_t len = field == 0 ? msg->method_len : field == 1 ? msg->path_len : msg->body_len;
		*out = wire_some_new( &wire_maybe_text_type, wire_text_temp( msg->bytes + from, len ) );
		return;
	}

	if( index < 0 || index < net.reqs_base + net.reqs_len || net.listener < 0 ) {
		*out = ( wire_val ){ .box = NULL };
		return;
	}

	wire_wait_on( &net.waiters );
}

static void net_method_calc( wire_obj* self, const wire_val* keys, const wire_val* next, wire_val* out ) {
	( void ) self;
	( void ) next;
	net_read( keys, 0, out );
}

static void net_path_calc( wire_obj* self, const wire_val* keys, const wire_val* next, wire_val* out ) {
	( void ) self;
	( void ) next;
	net_read( keys, 1, out );
}

static void net_body_calc( wire_obj* self, const wire_val* keys, const wire_val* next, wire_val* out ) {
	( void ) self;
	( void ) next;
	net_read( keys, 2, out );
}

static const wire_type* const net_keys[] = { &wire_int_type };
static const wire_member net_method_member = { "request_method", &wire_maybe_text_type, false, 1, net_keys, net_method_calc, 0 };
static const wire_member net_path_member = { "request_path", &wire_maybe_text_type, false, 1, net_keys, net_path_calc, 1 };
static const wire_member net_body_member = { "request_body", &wire_maybe_text_type, false, 1, net_keys, net_body_calc, 2 };
static const wire_class net_class = { "$wire_net", 0, 3, 0 };

static wire_val net_value( const wire_member* member, int64_t index ) {
	if( !net.obj ) net.obj = wire_obj_new( &net_class, true );
	wire_val key = { .i = index };
	return wire_read( net.obj, member, &key, NULL );
}

wire_val wire_request_method( int64_t index ) {
	return net_value( &net_method_member, index );
}

wire_val wire_request_path( int64_t index ) {
	return net_value( &net_path_member, index );
}

wire_val wire_request_body( int64_t index ) {
	return net_value( &net_body_member, index );
}

static const char* net_find( const char* data, size_t len, const char* part ) {
	size_t size = strlen( part );
	for( size_t i = 0; i + size <= len; ++i ) if( !memcmp( data + i, part, size ) ) return data + i;
	return NULL;
}

static bool net_has( const char* data, size_t len, const char* word ) {
	size_t size = strlen( word );
	for( size_t i = 0; i + size <= len; ++i ) if( !strncasecmp( data + i, word, size ) ) return true;
	return false;
}

typedef struct {
	const char* method;
	size_t method_len;
	const char* path;
	size_t path_len;
	const char* body;
	size_t body_len;
	bool keep;
} wire_head;

static size_t net_parse( const char* data, size_t len, wire_head* head ) {
	const char* end = net_find( data, len, "\r\n\r\n" );
	if( !end ) return 0;

	size_t top = end - data;
	const char* eol = net_find( data, top, "\r\n" );
	const char* first = eol ? eol : end;
	size_t size = 0;
	bool close = false;
	bool alive = false;

	for( const char* line = eol; line && line < end; ) {
		line += 2;
		const char* next = net_find( line, end - line, "\r\n" );
		size_t span = ( next ? next : end ) - line;
		if( span >= 15 && !strncasecmp( line, "content-length:", 15 ) ) size = strtoul( line + 15, NULL, 10 );
		if( span >= 11 && !strncasecmp( line, "connection:", 11 ) ) {
			close = close || net_has( line + 11, span - 11, "close" );
			alive = alive || net_has( line + 11, span - 11, "keep-alive" );
		}
		line = next;
	}

	if( len < top + 4 + size ) return 0;

	const char* space = memchr( data, ' ', first - data );
	const char* rest = space ? space + 1 : first;
	const char* stop = memchr( rest, ' ', first - rest );

	head->method = data;
	head->method_len = space ? space - data : 0;
	head->path = rest;
	head->path_len = ( stop ? stop : first ) - rest;
	head->body = end + 4;
	head->body_len = size;
	head->keep = stop && first - stop >= 9 && !memcmp( stop + 1, "HTTP/1.1", 8 ) ? !close : alive;

	return top + 4 + size;
}

static int net_head( char* head, size_t cap, int64_t status, int64_t len, bool keep ) {
	const char* reason = status == 200 ? "OK" : status == 201 ? "Created" : status == 400 ? "Bad Request" : status == 404 ? "Not Found" : status == 405 ? "Method Not Allowed" : status == 500 ? "Internal Server Error" : "Status";
	return snprintf( head, cap, "HTTP/1.1 %d %s\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: %lld\r\nConnection: %s\r\n\r\n", ( int ) status, reason, ( long long ) len, keep ? "keep-alive" : "close" );
}

static void conn_put( wire_conn* conn, const char* bytes, size_t len ) {
	if( conn->out_len + len > conn->out_cap ) {
		conn->out_cap = ( conn->out_len + len ) * 2 + 1024;
		conn->out = wire_grow( conn->out, conn->out_cap );
	}
	memcpy( conn->out + conn->out_len, bytes, len );
	conn->out_len += len;
}

static void conn_flush( wire_conn* conn ) {
	while( conn->out_pos < conn->out_len ) {
		ssize_t put = send( conn->fd, conn->out + conn->out_pos, conn->out_len - conn->out_pos, 0 );
		if( put > 0 ) {
			conn->out_pos += put;
			continue;
		}
		if( put < 0 && errno == EINTR ) continue;
		if( put < 0 && ( errno == EAGAIN || errno == EWOULDBLOCK ) ) return;
		close( conn->fd );
		conn->fd = -1;
		return;
	}
	conn->out_pos = conn->out_len = 0;
}

static void net_submit( wire_worker* worker, wire_conn* conn, const wire_head* head ) {
	size_t size = sizeof( wire_msg ) + head->method_len + head->path_len + head->body_len;
	wire_msg* msg = wire_slab_alloc( &worker->slab, size );

	msg->worker = worker;
	msg->conn = conn;
	msg->out = NULL;
	msg->out_len = 0;
	msg->size = size;
	msg->method_len = head->method_len;
	msg->path_len = head->path_len;
	msg->body_len = head->body_len;
	msg->keep = head->keep;
	memcpy( msg->bytes, head->method, head->method_len );
	memcpy( msg->bytes + head->method_len, head->path, head->path_len );
	memcpy( msg->bytes + head->method_len + head->path_len, head->body, head->body_len );

	conn->busy = true;
	queue_push( &net.inbox, &msg->link );
	wake_signal( &net.wake );
}

static void conn_feed( wire_worker* worker, wire_conn* conn ) {
	while( !conn->busy && !conn->done && conn->fd >= 0 ) {
		wire_head head;
		size_t used = net_parse( conn->in, conn->in_len, &head );
		if( !used ) return;
		net_submit( worker, conn, &head );
		memmove( conn->in, conn->in + used, conn->in_len - used );
		conn->in_len -= used;
	}
}

static void conn_read( wire_worker* worker, wire_conn* conn ) {
	if( conn->in_cap - conn->in_len < 4096 ) {
		conn->in_cap = conn->in_cap * 2 + 4096;
		conn->in = wire_grow( conn->in, conn->in_cap );
	}

	ssize_t got = recv( conn->fd, conn->in + conn->in_len, conn->in_cap - conn->in_len, 0 );
	if( got < 0 && ( errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ) ) return;
	if( got <= 0 ) {
		conn->done = true;
		if( got < 0 ) conn->out_pos = conn->out_len = 0;
		return;
	}

	conn->in_len += got;
	conn_feed( worker, conn );
}

static void conn_free( wire_worker* worker, wire_conn* conn ) {
	if( conn->fd >= 0 ) close( conn->fd );
	free( conn->in );
	free( conn->out );
	wire_slab_free( &worker->slab, conn, sizeof( wire_conn ) );
}

static void worker_accept( wire_worker* worker ) {
	int fd = accept( net.listener, NULL, NULL );
	if( fd < 0 ) return;

	fd_nonblock( fd );
	int on = 1;
	setsockopt( fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on );
#ifdef SO_NOSIGPIPE
	setsockopt( fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on );
#endif

	wire_conn* conn = wire_slab_alloc( &worker->slab, sizeof( wire_conn ) );
	*conn = ( wire_conn ){ .fd = fd };

	if( worker->conns_len == worker->conns_cap ) {
		worker->conns_cap = worker->conns_cap * 2 + 16;
		worker->conns = wire_grow( worker->conns, sizeof( wire_conn* ) * worker->conns_cap );
	}
	worker->conns[ worker->conns_len++ ] = conn;
}

static void worker_answers( wire_worker* worker ) {
	wire_hop* link;
	while( ( link = queue_pop( &worker->outbox ) ) ) {
		wire_msg* msg = ( wire_msg* ) link;
		wire_conn* conn = msg->conn;
		conn->busy = false;
		if( conn->fd >= 0 ) {
			conn_put( conn, msg->out, msg->out_len );
			if( !msg->keep ) conn->done = true;
			conn_feed( worker, conn );
		}
		free( msg->out );
		wire_slab_free( &worker->slab, msg, msg->size );
	}
}

static void worker_sweep( wire_worker* worker ) {
	for( int i = worker->conns_len - 1; i >= 0; --i ) {
		wire_conn* conn = worker->conns[ i ];
		if( conn->fd >= 0 && conn->out_pos < conn->out_len ) conn_flush( conn );
		if( conn->busy ) continue;
		if( conn->fd >= 0 && !( conn->done && conn->out_pos == conn->out_len ) ) continue;
		conn_free( worker, conn );
		worker->conns[ i ] = worker->conns[ --worker->conns_len ];
	}
}

static void* worker_main( void* arg ) {
	wire_worker* worker = arg;

	while( !atomic_load( &net.stop ) ) {
		worker_answers( worker );
		worker_sweep( worker );

		int count = 2 + worker->conns_len;
		if( count > worker->fds_cap ) {
			worker->fds_cap = count * 2;
			worker->fds = wire_grow( worker->fds, sizeof( struct pollfd ) * worker->fds_cap );
		}

		struct pollfd* fds = worker->fds;
		fds[ 0 ] = ( struct pollfd ){ worker->wake.read, POLLIN, 0 };
		fds[ 1 ] = ( struct pollfd ){ net.listener, POLLIN, 0 };
		for( int i = 0; i < worker->conns_len; ++i ) {
			wire_conn* conn = worker->conns[ i ];
			short events = ( !conn->busy && !conn->done ? POLLIN : 0 ) | ( conn->out_pos < conn->out_len ? POLLOUT : 0 );
			fds[ i + 2 ] = ( struct pollfd ){ events && conn->fd >= 0 ? conn->fd : -1, events, 0 };
		}

		atomic_store( &worker->wake.armed, true );
		int ready = poll( fds, count, queue_busy( &worker->outbox ) ? 0 : -1 );
		atomic_store( &worker->wake.armed, false );
		if( ready <= 0 ) continue;

		if( fds[ 0 ].revents ) wake_drain( &worker->wake );
		if( fds[ 1 ].revents & POLLIN ) worker_accept( worker );

		for( int i = 0; i < count - 2; ++i ) {
			wire_conn* conn = worker->conns[ i ];
			if( !fds[ i + 2 ].revents || conn->fd < 0 ) continue;
			if( fds[ i + 2 ].revents & ( POLLIN | POLLHUP | POLLERR ) && !conn->busy && !conn->done ) conn_read( worker, conn );
			if( conn->fd >= 0 && conn->out_pos < conn->out_len ) conn_flush( conn );
		}
	}

	worker_answers( worker );
	for( int i = 0; i < worker->conns_len; ++i ) {
		wire_conn* conn = worker->conns[ i ];
		if( conn->fd >= 0 && conn->out_pos < conn->out_len ) conn_flush( conn );
		conn_free( worker, conn );
	}
	free( worker->conns );
	free( worker->fds );
	return NULL;
}

static bool net_drain( void ) {
	bool news = false;
	wire_hop* link;

	int64_t done = 0;
	while( done < net.reqs_len && !net.reqs[ done ] ) ++done;
	if( done >= 64 && done * 2 >= net.reqs_len ) {
		memmove( net.reqs, net.reqs + done, sizeof( wire_msg* ) * ( net.reqs_len - done ) );
		net.reqs_len -= done;
		net.reqs_base += done;
	}

	while( ( link = queue_pop( &net.inbox ) ) ) {
		if( net.reqs_len == net.reqs_cap ) {
			net.reqs_cap = net.reqs_cap * 2 + 16;
			net.reqs = wire_grow( net.reqs, sizeof( wire_msg* ) * net.reqs_cap );
		}
		net.reqs[ net.reqs_len++ ] = ( wire_msg* ) link;
		news = true;
	}

	return news;
}

static void net_flush( void ) {
	for( int i = 0; i < net.workers_len; ++i ) {
		wire_worker* worker = &net.workers[ i ];
		if( !worker->dirty ) continue;
		worker->dirty = false;
		wake_signal( &worker->wake );
	}
}

static bool net_active( void ) {
	return net.waiters.len > 0;
}

static bool net_step( void ) {
	net_flush();

	bool stdin_ready = false;
	bool news = net_drain();

	if( !news ) {
		atomic_store( &net.wake.armed, true );
		if( !queue_busy( &net.inbox ) ) {
			struct pollfd fds[ 2 ] = { { net.wake.read, POLLIN, 0 }, { input.waiters.len > 0 ? 0 : -1, POLLIN, 0 } };
			while( poll( fds, 2, -1 ) < 0 && errno == EINTR ) {}
			stdin_ready = fds[ 1 ].revents != 0;
		}
		atomic_store( &net.wake.armed, false );
		wake_drain( &net.wake );
		news = net_drain();
	}

	if( stdin_ready ) stdin_pull();

	if( news ) {
		wire_wake_all( &net.waiters );
	}

	return news || stdin_ready;
}

static void net_done( void ) {
	if( net.listener >= 0 ) {
		net_flush();
		atomic_store( &net.stop, true );
		for( int i = 0; i < net.workers_len; ++i ) wake_kick( &net.workers[ i ].wake );
		for( int i = 0; i < net.workers_len; ++i ) pthread_join( net.workers[ i ].thread, NULL );

		net_drain();
		for( int64_t i = 0; i < net.reqs_len; ++i ) {
			wire_msg* msg = net.reqs[ i ];
			if( msg ) wire_slab_free( &msg->worker->slab, msg, msg->size );
		}
		net.reqs_base += net.reqs_len;
		net.reqs_len = 0;

		for( int i = 0; i < net.workers_len; ++i ) {
			wire_worker* worker = &net.workers[ i ];
			wire_hop* link;
			while( ( link = queue_pop( &worker->outbox ) ) ) {
				wire_msg* msg = ( wire_msg* ) link;
				free( msg->out );
				wire_slab_free( &worker->slab, msg, msg->size );
			}
			wake_close( &worker->wake );
		}

		free( net.workers );
		net.workers = NULL;
		net.workers_len = 0;
		wake_close( &net.wake );
		close( net.listener );
		net.listener = -1;
	}

	if( !net.obj ) return;
	wire_obj_destroy( net.obj );
	net.obj = NULL;
}

static int net_threads( void ) {
	const char* env = getenv( "WIRE_THREADS" );
	long count = env ? strtol( env, NULL, 10 ) : sysconf( _SC_NPROCESSORS_ONLN );
	return count < 1 ? 1 : count > 256 ? 256 : ( int ) count;
}

bool wire_serve( int64_t port ) {
	if( net.listener >= 0 ) return false;

	signal( SIGPIPE, SIG_IGN );
	int fd = socket( AF_INET, SOCK_STREAM, 0 );
	if( fd < 0 ) return false;

	int on = 1;
	setsockopt( fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on );

	struct sockaddr_in addr = { 0 };
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl( INADDR_ANY );
	addr.sin_port = htons( ( uint16_t ) port );

	if( bind( fd, ( struct sockaddr* ) &addr, sizeof addr ) < 0 || listen( fd, 1024 ) < 0 ) {
		close( fd );
		return false;
	}

	fd_nonblock( fd );
	net.listener = fd;
	atomic_store( &net.stop, false );
	wake_init( &net.wake );
	queue_init( &net.inbox );

	net.workers_len = net_threads();
	net.workers = wire_grow( NULL, sizeof( wire_worker ) * net.workers_len );
	memset( net.workers, 0, sizeof( wire_worker ) * net.workers_len );

	for( int i = 0; i < net.workers_len; ++i ) {
		wire_worker* worker = &net.workers[ i ];
		wake_init( &worker->wake );
		queue_init( &worker->outbox );
	}

	for( int i = 0; i < net.workers_len; ++i ) {
		if( pthread_create( &net.workers[ i ].thread, NULL, worker_main, &net.workers[ i ] ) ) wire_panic( "can't start network thread" );
	}

	return true;
}

bool wire_respond( int64_t index, int64_t status, wire_val body ) {
	wire_msg* msg = index >= 0 && index < net.reqs_base + net.reqs_len ? net_req( index ) : NULL;
	if( !msg ) return false;

	wire_worker* worker = msg->worker;
	wire_text* own = ( wire_text* ) body.box;

	char head[ 256 ];
	int size = net_head( head, sizeof head, status, own->len, msg->keep );
	msg->out_len = size + own->len;
	msg->out = wire_grow( NULL, msg->out_len );
	memcpy( msg->out, head, size );
	memcpy( msg->out + size, own->bytes, own->len );

	net.reqs[ index - net.reqs_base ] = NULL;
	worker->dirty = true;
	queue_push( &worker->outbox, &msg->link );
	return true;
}

#else

static bool net_active( void ) {
	return false;
}

static bool net_step( void ) {
	return false;
}

static void net_flush( void ) {}

static void net_done( void ) {}

wire_val wire_request_method( int64_t index ) {
	( void ) index;
	return ( wire_val ){ .box = NULL };
}

wire_val wire_request_path( int64_t index ) {
	return wire_request_method( index );
}

wire_val wire_request_body( int64_t index ) {
	return wire_request_method( index );
}

bool wire_serve( int64_t port ) {
	( void ) port;
	return false;
}

bool wire_respond( int64_t index, int64_t status, wire_val body ) {
	( void ) index;
	( void ) status;
	( void ) body;
	return false;
}

#endif

static wire_val file_load( wire_val path ) {
	FILE* file = fopen( ( ( wire_text* ) path.box )->bytes, "rb" );
	if( !file ) return ( wire_val ){ .box = NULL };

	wire_buf buf = { 0 };
	char chunk[ 4096 ];
	size_t got;
	while( ( got = fread( chunk, 1, sizeof chunk, file ) ) > 0 ) wire_buf_lit( &buf, chunk, got );
	fclose( file );

	wire_val text = wire_text_temp( buf.data ? buf.data : "", buf.len );
	free( buf.data );
	return wire_some_new( &wire_maybe_text_type, text );
}

static void file_calc( wire_obj* self, const wire_val* keys, const wire_val* next, wire_val* out ) {
	( void ) self;
	( void ) next;
	*out = file_load( keys[ 0 ] );
}

static const wire_type* const file_keys[] = { &wire_text_type };
static const wire_member file_member = { "file", &wire_maybe_text_type, false, 1, file_keys, file_calc, 1 };

wire_val wire_file( wire_val path ) {
	stdin_ensure();
	return wire_read( input.obj, &file_member, &path, NULL );
}

bool wire_write( wire_val path, wire_val text ) {
	FILE* file = fopen( ( ( wire_text* ) path.box )->bytes, "wb" );
	if( !file ) return false;
	wire_text* own = ( wire_text* ) text.box;
	bool ok = fwrite( own->bytes, 1, own->len, file ) == ( size_t ) own->len;
	ok = fclose( file ) == 0 && ok;
	stdin_ensure();
	wire_stale( input.obj, &file_member, &path );
	return ok;
}

int64_t wire_exec( wire_val command, wire_val args ) {
	wire_list* list = ( wire_list* ) args.box;
	char** argv = wire_grow( NULL, sizeof( char* ) * ( list->len + 2 ) );
	argv[ 0 ] = ( ( wire_text* ) command.box )->bytes;
	for( int64_t i = 0; i < list->len; ++i ) argv[ i + 1 ] = ( ( wire_text* ) list->items[ i ].box )->bytes;
	argv[ list->len + 1 ] = NULL;

	fflush( stdout );
	fflush( stderr );

#ifdef _WIN32
	int64_t code = _spawnvp( _P_WAIT, argv[ 0 ], ( const char* const* ) argv );
#elif defined( __wasi__ )
	int64_t code = 127;
#else
	int64_t code = -1;
	pid_t pid = fork();
	if( pid == 0 ) {
		execvp( argv[ 0 ], argv );
		_exit( 127 );
	}
	if( pid > 0 ) {
		int status = 0;
		if( waitpid( pid, &status, 0 ) == pid ) code = WIFEXITED( status ) ? WEXITSTATUS( status ) : -1;
	}
#endif

	free( argv );
	stdin_ensure();
	wire_stale( input.obj, &file_member, NULL );
	return code;
}

static int name_cmp( const void* left, const void* right ) {
	return strcmp( *( char* const* ) left, *( char* const* ) right );
}

wire_val wire_dir( wire_val path ) {
	const char* dir = ( ( wire_text* ) path.box )->bytes;
	char** names = NULL;
	int64_t len = 0;
	int64_t cap = 0;

#ifdef _WIN32
	wire_buf mask = { 0 };
	wire_buf_lit( &mask, dir, strlen( dir ) );
	wire_buf_lit( &mask, "/*", 3 );
	struct _finddata_t found;
	intptr_t handle = _findfirst( mask.data, &found );
	free( mask.data );
	if( handle == -1 ) return ( wire_val ){ .box = NULL };
	do {
		const char* name = found.name;
#else
	DIR* handle = opendir( dir );
	if( !handle ) return ( wire_val ){ .box = NULL };
	struct dirent* entry;
	while( ( entry = readdir( handle ) ) ) {
		const char* name = entry->d_name;
#endif
		if( !strcmp( name, "." ) || !strcmp( name, ".." ) ) continue;
		if( len == cap ) {
			cap = cap * 2 + 16;
			names = wire_grow( names, sizeof( char* ) * cap );
		}
		size_t size = strlen( name ) + 1;
		names[ len ] = wire_grow( NULL, size );
		memcpy( names[ len++ ], name, size );
#ifdef _WIN32
	} while( _findnext( handle, &found ) == 0 );
	_findclose( handle );
#else
	}
	closedir( handle );
#endif

	if( len ) qsort( names, len, sizeof( char* ), name_cmp );

	wire_list_builder builder;
	wire_list_begin_cap( &builder, &wire_list_text_type, len );
	for( int64_t i = 0; i < len; ++i ) {
		wire_list_add( &builder, wire_text_temp( names[ i ], strlen( names[ i ] ) ) );
		free( names[ i ] );
	}
	free( names );

	return wire_some_new( &wire_maybe_list_text_type, wire_list_end( &builder ) );
}

static int args_len = 0;
static char** args_all = NULL;

wire_val wire_arg( int64_t index ) {
	if( index < 0 || index + 1 >= args_len ) return ( wire_val ){ .box = NULL };
	const char* arg = args_all[ index + 1 ];
	return wire_some_new( &wire_maybe_text_type, wire_text_temp( arg, strlen( arg ) ) );
}

void wire_platform_start( int argc, char** argv ) {
	args_len = argc;
	args_all = argv;
	stdin_ensure();
}

void wire_platform_test( void ) {
	stdin_ensure();
	input.eof = true;
}

int wire_platform_pump( void ) {
	if( net_active() ) return net_step();
	if( !input.waiters.len ) return -1;
	net_flush();
	stdin_pull();
	return 1;
}

void wire_platform_done( void ) {
	net_done();
}

int64_t wire_platform_values( void ) {
	return input.kept + 1;
}

int64_t wire_platform_nodes( void ) {
	return 1;
}
