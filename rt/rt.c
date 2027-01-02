#include "rt.h"
#include "hamt.h"
#include "platform.h"

#define memcpy __builtin_memcpy
#define memmove __builtin_memmove
#define memset __builtin_memset
#define memcmp __builtin_memcmp
#define strlen __builtin_strlen

int64_t wire_live = 0;
int wire_failures = 0;
wire_box* wire_owned = NULL;

const wire_type wire_text_type = { WIRE_TEXT, NULL, 0, NULL };
const wire_type wire_int_type = { WIRE_INT, NULL, 0, NULL };
const wire_type wire_maybe_text_type = { WIRE_MAYBE, &wire_text_type, 0, NULL };
const wire_type wire_list_text_type = { WIRE_LIST, &wire_text_type, 0, NULL };
const wire_type wire_maybe_list_text_type = { WIRE_MAYBE, &wire_list_text_type, 0, NULL };

static void say( int stream, const char* text ) {
	wire_out( stream, text, strlen( text ) );
}

static int int_text( char* chunk, int64_t value ) {
	char digits[ 20 ];
	uint64_t rest = value < 0 ? 0 - ( uint64_t ) value : ( uint64_t ) value;
	int len = 0;
	int size = 0;
	do {
		digits[ len++ ] = ( char ) ( '0' + rest % 10 );
		rest /= 10;
	} while( rest );
	if( value < 0 ) chunk[ size++ ] = '-';
	while( len ) chunk[ size++ ] = digits[ --len ];
	return size;
}

static void say_int( int stream, int64_t value ) {
	char chunk[ 24 ];
	wire_out( stream, chunk, int_text( chunk, value ) );
}

_Noreturn void wire_panic( const char* message ) {
	say( 2, "$wire: " );
	say( 2, message );
	say( 2, "\n" );
	wire_halt( -1 );
}

void* wire_grow( void* data, size_t size ) {
	void* next = wire_mem_grow( data, size );
	if( !next && size ) wire_panic( "out of memory" );
	return next;
}

enum { POOL_STEP = WIRE_POOL_STEP, POOL_MAX = WIRE_POOL_MAX, POOL_CHUNK = WIRE_POOL_CHUNK };

static wire_slab pool;

void* wire_slab_alloc( wire_slab* slab, size_t size ) {
	if( size > POOL_MAX ) {
		void* block = wire_mem_alloc( size );
		if( !block ) wire_panic( "out of memory" );
		return block;
	}

	size_t index = ( size + POOL_STEP - 1 ) / POOL_STEP;
	void* block = slab->free[ index ];
	if( block ) {
		slab->free[ index ] = *( void** ) block;
		return block;
	}

	size_t bytes = index * POOL_STEP;
	if( slab->left < bytes ) {
		slab->chunk = wire_mem_alloc( POOL_CHUNK );
		if( !slab->chunk ) wire_panic( "out of memory" );
		slab->left = POOL_CHUNK;
	}
	block = slab->chunk;
	slab->chunk += bytes;
	slab->left -= bytes;
	return block;
}

void wire_slab_free( wire_slab* slab, void* block, size_t size ) {
	if( !block ) return;
	if( size > POOL_MAX ) {
		wire_mem_free( block );
		return;
	}
	size_t index = ( size + POOL_STEP - 1 ) / POOL_STEP;
	*( void** ) block = slab->free[ index ];
	slab->free[ index ] = block;
}

void* wire_pool_alloc( size_t size ) {
	return wire_slab_alloc( &pool, size );
}

void wire_pool_free( void* block, size_t size ) {
	wire_slab_free( &pool, block, size );
}

static void* pool_grow( void* block, size_t old, size_t size ) {
	if( old > POOL_MAX && size > POOL_MAX ) {
		void* next = wire_mem_grow( block, size );
		if( !next ) wire_panic( "out of memory" );
		return next;
	}
	if( ( old + POOL_STEP - 1 ) / POOL_STEP == ( size + POOL_STEP - 1 ) / POOL_STEP ) return block;
	void* next = wire_pool_alloc( size );
	if( block ) memcpy( next, block, old < size ? old : size );
	wire_pool_free( block, old );
	return next;
}

static void* box_alloc( size_t size ) {
	void* box = wire_pool_alloc( size );
	memset( box, 0, size );
	wire_live += 1;
	return box;
}

static void box_free( void* box, size_t size ) {
	wire_live -= 1;
	wire_pool_free( box, size );
}

static void* value_alloc( size_t size, const wire_type* type ) {
	wire_box* box = box_alloc( size );
	box->rc = 1;
	box->size = ( uint32_t ) size;
	box->type = type;
	return box;
}

static bool dict_eq( const wire_type* type, wire_val left, wire_val right );
static void store_release( wire_store* store );

static bool boxed( const wire_type* type ) {
	return wire_boxed( type );
}

void wire_free( wire_box* box ) {
	wire_val value = { .box = box };
	const wire_type* own = box->type;

	switch( own->kind ) {

		case WIRE_LIST: {
			store_release( ( ( wire_list* ) value.box )->store );
			break;
		}

		case WIRE_MAYBE: {
			wire_some* some = ( wire_some* ) value.box;
			wire_release( own->item, some->value );
			break;
		}

		case WIRE_RECORD: {
			wire_record* record = ( wire_record* ) value.box;
			for( int i = 0; i < own->fields; ++i ) wire_release( own->field_types[ i ], record->fields[ i ] );
			break;
		}

		case WIRE_TEXT:
			wire_mem_free( ( ( wire_text* ) value.box )->marks );
			break;

		case WIRE_DICT:
			wire_hamt_release( own, ( ( wire_dict* ) value.box )->root );
			break;

		default:
			break;
	}

	box_free( value.box, value.box->size );
}

typedef struct {
	const wire_type* type;
	wire_val value;
	void* raw;
} wire_held;

static struct {
	wire_held* items;
	int len;
	int cap;
} scope;

static int hold( const wire_type* type, wire_val value, void* raw ) {
	if( scope.len == scope.cap ) {
		scope.cap = scope.cap * 2 + 64;
		scope.items = wire_grow( scope.items, sizeof( wire_held ) * scope.cap );
	}
	scope.items[ scope.len ] = ( wire_held ){ type, value, raw };
	return scope.len++;
}

static void scope_end( int mark ) {
	while( scope.len > mark ) {
		wire_held held = scope.items[ --scope.len ];
		if( held.raw ) wire_mem_free( held.raw );
		else wire_release( held.type, held.value );
	}
}

wire_val wire_keep( const wire_type* type, wire_val value ) {
	if( boxed( type ) && value.box ) hold( type, value, NULL );
	return value;
}

bool wire_eq( const wire_type* type, wire_val left, wire_val right ) {
	switch( type->kind ) {

		case WIRE_VOID: return true;
		case WIRE_INT: return left.i == right.i;
		case WIRE_FLOAT: return left.f == right.f;
		case WIRE_BOOL: return left.b == right.b;
		case WIRE_OBJECT: return left.obj == right.obj;

		case WIRE_TEXT: {
			if( left.box == right.box ) return true;
			wire_text* a = ( wire_text* ) left.box;
			wire_text* b = ( wire_text* ) right.box;
			return a->len == b->len && memcmp( a->bytes, b->bytes, a->len ) == 0;
		}

		case WIRE_LIST: {
			if( left.box == right.box ) return true;
			wire_list* a = ( wire_list* ) left.box;
			wire_list* b = ( wire_list* ) right.box;
			if( a->len != b->len ) return false;
			for( int64_t i = 0; i < a->len; ++i ) {
				if( !wire_eq( type->item, a->items[ i ], b->items[ i ] ) ) return false;
			}
			return true;
		}

		case WIRE_MAYBE: {
			if( left.box == right.box ) return true;
			if( !left.box || !right.box ) return false;
			return wire_eq( type->item, ( ( wire_some* ) left.box )->value, ( ( wire_some* ) right.box )->value );
		}

		case WIRE_DICT: return dict_eq( type, left, right );

		case WIRE_RECORD: {
			if( left.box == right.box ) return true;
			wire_record* a = ( wire_record* ) left.box;
			wire_record* b = ( wire_record* ) right.box;
			for( int i = 0; i < type->fields; ++i ) {
				if( !wire_eq( type->field_types[ i ], a->fields[ i ], b->fields[ i ] ) ) return false;
			}
			return true;
		}

	}

	return false;
}

static wire_text* text_new( int64_t len ) {
	wire_text* text = value_alloc( sizeof( wire_text ) + len + 1, &wire_text_type );
	text->len = len;
	return text;
}

wire_val wire_text_raw( const char* bytes, int64_t len ) {
	wire_text* text = text_new( len );
	memcpy( text->bytes, bytes, len );
	return ( wire_val ){ .box = &text->head };
}

wire_val wire_text_temp( const char* bytes, int64_t len ) {
	return wire_keep( &wire_text_type, wire_text_raw( bytes, len ) );
}

static struct {
	const char** keys;
	wire_val* texts;
	uint32_t cap;
	uint32_t len;
} lits;

static uint32_t lit_slot( const char* bytes ) {
	uint64_t h = ( uint64_t ) ( uintptr_t ) bytes * 0x9e3779b97f4a7c15ull;
	return ( uint32_t ) ( h >> 32 ) & ( lits.cap - 1 );
}

wire_val wire_text_lit( const char* bytes, int64_t len ) {
	if( lits.cap ) {
		for( uint32_t i = lit_slot( bytes ); lits.keys[ i ]; i = ( i + 1 ) & ( lits.cap - 1 ) ) {
			if( lits.keys[ i ] == bytes && ( ( wire_text* ) lits.texts[ i ].box )->len == len ) return lits.texts[ i ];
		}
	}

	if( ( lits.len + 1 ) * 2 > lits.cap ) {
		const char** keys = lits.keys;
		wire_val* texts = lits.texts;
		uint32_t cap = lits.cap;
		lits.cap = cap ? cap * 2 : 64;
		lits.keys = wire_grow( NULL, sizeof( char* ) * lits.cap );
		memset( lits.keys, 0, sizeof( char* ) * lits.cap );
		lits.texts = wire_grow( NULL, sizeof( wire_val ) * lits.cap );
		for( uint32_t j = 0; j < cap; ++j ) {
			if( !keys[ j ] ) continue;
			uint32_t i = lit_slot( keys[ j ] );
			while( lits.keys[ i ] ) i = ( i + 1 ) & ( lits.cap - 1 );
			lits.keys[ i ] = keys[ j ];
			lits.texts[ i ] = texts[ j ];
		}
		wire_mem_free( keys );
		wire_mem_free( texts );
	}

	wire_val text = wire_text_raw( bytes, len );
	wire_live -= 1;
	uint32_t i = lit_slot( bytes );
	while( lits.keys[ i ] ) i = ( i + 1 ) & ( lits.cap - 1 );
	lits.keys[ i ] = bytes;
	lits.texts[ i ] = text;
	lits.len += 1;
	return text;
}

wire_val wire_text_c( const char* bytes ) {
	return wire_text_temp( bytes ? bytes : "", bytes ? ( int64_t ) strlen( bytes ) : 0 );
}

wire_val wire_text_cat( wire_val left, wire_val right ) {
	wire_text* a = ( wire_text* ) left.box;
	wire_text* b = ( wire_text* ) right.box;
	wire_text* text = text_new( a->len + b->len );
	memcpy( text->bytes, a->bytes, a->len );
	memcpy( text->bytes + a->len, b->bytes, b->len );
	return wire_keep( &wire_text_type, ( wire_val ){ .box = &text->head } );
}

wire_val wire_text_cat_own( wire_val left, wire_val right, bool own ) {
	wire_text* a = ( wire_text* ) left.box;
	wire_text* b = ( wire_text* ) right.box;
	if( !own || a->head.rc != 1 ) return wire_text_cat( left, right );

	int64_t len = a->len + b->len;
	if( sizeof( wire_text ) + len + 1 > a->head.size ) {
		int64_t cap = len * 2 + 16;
		wire_text* text = value_alloc( sizeof( wire_text ) + cap + 1, &wire_text_type );
		text->len = len;
		memcpy( text->bytes, a->bytes, a->len );
		memcpy( text->bytes + a->len, b->bytes, b->len );
		return wire_keep( &wire_text_type, ( wire_val ){ .box = &text->head } );
	}

	memmove( a->bytes + a->len, b->bytes, b->len );
	a->len = len;
	a->bytes[ len ] = 0;
	a->hash = 0;
	a->ascii = 0;
	wire_mem_free( a->marks );
	a->marks = NULL;
	return left;
}

int wire_text_cmp( wire_val left, wire_val right ) {
	wire_text* a = ( wire_text* ) left.box;
	wire_text* b = ( wire_text* ) right.box;
	int64_t len = a->len < b->len ? a->len : b->len;
	int order = memcmp( a->bytes, b->bytes, len );
	if( order ) return order;
	return a->len < b->len ? -1 : a->len > b->len ? 1 : 0;
}

static bool tail_byte( char byte ) {
	return ( ( unsigned char ) byte & 0xC0 ) == 0x80;
}

static bool text_ascii( wire_text* text ) {
	if( !text->ascii ) {
		text->ascii = 1;
		for( int64_t i = 0; i < text->len; ++i ) {
			if( ( unsigned char ) text->bytes[ i ] >= 0x80 ) {
				text->ascii = 2;
				break;
			}
		}
	}
	return text->ascii == 1;
}

enum { MARK_STEP = 64, MARK_FROM = 256 };

static int64_t* text_marks( wire_text* text ) {
	if( text->marks ) return text->marks;
	int64_t cap = text->len / MARK_STEP + 2;
	int64_t* marks = wire_grow( NULL, sizeof( int64_t ) * ( cap + 1 ) );
	int64_t count = 0;
	int64_t seen = 0;
	for( int64_t i = 0; i < text->len; ++i ) {
		if( tail_byte( text->bytes[ i ] ) ) continue;
		if( seen % MARK_STEP == 0 ) marks[ 1 + count++ ] = i;
		seen += 1;
	}
	marks[ 0 ] = count;
	return text->marks = marks;
}

static int64_t byte_at( wire_text* text, int64_t point ) {
	if( text_ascii( text ) ) return point < text->len ? point : text->len;
	int64_t index = 0;
	int64_t seen = 0;
	if( text->len >= MARK_FROM ) {
		int64_t* marks = text_marks( text );
		int64_t mark = point / MARK_STEP;
		if( mark >= marks[ 0 ] ) mark = marks[ 0 ] - 1;
		if( mark > 0 ) {
			index = marks[ 1 + mark ];
			seen = mark * MARK_STEP;
		}
	}
	while( index < text->len ) {
		if( !tail_byte( text->bytes[ index ] ) ) {
			if( seen == point ) return index;
			seen += 1;
		}
		index += 1;
	}
	return text->len;
}

static int64_t point_at( wire_text* text, int64_t byte ) {
	if( text_ascii( text ) ) return byte;
	int64_t from = 0;
	int64_t count = 0;
	if( text->len >= MARK_FROM ) {
		int64_t* marks = text_marks( text );
		int64_t low = 0;
		int64_t high = marks[ 0 ] - 1;
		while( low < high ) {
			int64_t middle = ( low + high + 1 ) / 2;
			if( marks[ 1 + middle ] <= byte ) low = middle;
			else high = middle - 1;
		}
		if( low > 0 && marks[ 1 + low ] <= byte ) {
			from = marks[ 1 + low ];
			count = low * MARK_STEP;
		}
	}
	for( int64_t i = from; i < byte; ++i ) if( !tail_byte( text->bytes[ i ] ) ) count += 1;
	return count;
}

int64_t wire_text_size( wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	return point_at( own, own->len );
}

static bool blank( char byte ) {
	return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

wire_val wire_text_trim( wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	int64_t from = 0;
	int64_t to = own->len;
	while( from < to && blank( own->bytes[ from ] ) ) from += 1;
	while( to > from && blank( own->bytes[ to - 1 ] ) ) to -= 1;
	return wire_text_temp( own->bytes + from, to - from );
}

wire_val wire_text_slice( wire_val text, int64_t from, int64_t to ) {
	wire_text* own = ( wire_text* ) text.box;
	int64_t size = point_at( own, own->len );
	if( from < 0 ) from = 0;
	if( to > size ) to = size;
	if( to < from ) to = from;
	int64_t begin = byte_at( own, from );
	int64_t end = byte_at( own, to );
	wire_val out = wire_text_temp( own->bytes + begin, end - begin );
	if( own->ascii == 1 ) ( ( wire_text* ) out.box )->ascii = 1;
	return out;
}

static int64_t search( wire_text* text, wire_text* part, int64_t from ) {
	if( part->len == 0 ) return from;
	char first = part->bytes[ 0 ];
	for( int64_t i = from; i + part->len <= text->len; ++i ) {
		if( text->bytes[ i ] != first ) continue;
		if( memcmp( text->bytes + i, part->bytes, part->len ) == 0 ) return i;
	}
	return -1;
}

wire_val wire_text_find( const wire_type* type, wire_val text, wire_val part ) {
	wire_text* own = ( wire_text* ) text.box;
	int64_t found = search( own, ( wire_text* ) part.box, 0 );
	if( found < 0 ) return ( wire_val ){ .box = NULL };
	return wire_some_new( type, ( wire_val ){ .i = point_at( own, found ) } );
}

wire_val wire_text_chars( const wire_type* type, wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	wire_list_builder builder;
	wire_list_begin( &builder, type );
	int64_t index = 0;
	while( index < own->len ) {
		int64_t end = index + 1;
		while( end < own->len && tail_byte( own->bytes[ end ] ) ) end += 1;
		wire_list_add( &builder, wire_text_temp( own->bytes + index, end - index ) );
		index = end;
	}
	return wire_list_end( &builder );
}

wire_val wire_text_bytes( const wire_type* type, wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	wire_list_builder builder;
	wire_list_begin_cap( &builder, type, own->len );
	for( int64_t i = 0; i < own->len; ++i ) wire_list_add( &builder, ( wire_val ){ .i = ( unsigned char ) own->bytes[ i ] } );
	return wire_list_end( &builder );
}

wire_val wire_text_split( const wire_type* type, wire_val text, wire_val separator ) {
	wire_text* own = ( wire_text* ) text.box;
	wire_text* sep = ( wire_text* ) separator.box;
	if( !sep->len ) return wire_text_chars( type, text );

	wire_list_builder builder;
	wire_list_begin( &builder, type );
	int64_t from = 0;
	while( true ) {
		int64_t found = search( own, sep, from );
		int64_t end = found < 0 ? own->len : found;
		wire_list_add( &builder, wire_text_temp( own->bytes + from, end - from ) );
		if( found < 0 ) break;
		from = found + sep->len;
	}
	return wire_list_end( &builder );
}

wire_val wire_text_int( const wire_type* type, wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	if( !own->len || blank( own->bytes[ 0 ] ) ) return ( wire_val ){ .box = NULL };
	const char* at = own->bytes;
	const char* end = at + own->len;
	while( at < end && ( *at == ' ' || ( *at >= '\t' && *at <= '\r' ) ) ) at += 1;
	bool minus = at < end && *at == '-';
	if( at < end && ( *at == '-' || *at == '+' ) ) at += 1;
	if( at == end ) return ( wire_val ){ .box = NULL };
	uint64_t limit = minus ? ( uint64_t ) INT64_MAX + 1 : ( uint64_t ) INT64_MAX;
	uint64_t value = 0;
	for( ; at < end; ++at ) {
		if( *at < '0' || *at > '9' ) return ( wire_val ){ .box = NULL };
		uint64_t digit = ( uint64_t ) ( *at - '0' );
		value = value > ( limit - digit ) / 10 ? limit : value * 10 + digit;
	}
	return wire_some_new( type, ( wire_val ){ .i = minus ? ( int64_t ) ( 0 - value ) : ( int64_t ) value } );
}

wire_val wire_text_float( const wire_type* type, wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	if( !own->len || blank( own->bytes[ 0 ] ) ) return ( wire_val ){ .box = NULL };
	const char* end = NULL;
	double value = wire_float_parse( own->bytes, &end );
	bool whole = end == own->bytes + own->len;
	if( !whole ) return ( wire_val ){ .box = NULL };
	return wire_some_new( type, ( wire_val ){ .f = value } );
}

void wire_buf_lit( wire_buf* buf, const char* bytes, int64_t len ) {
	if( buf->len + len > buf->cap ) {
		buf->cap = ( buf->len + len ) * 2 + 16;
		buf->data = wire_grow( buf->data, buf->cap );
	}
	memcpy( buf->data + buf->len, bytes, len );
	buf->len += len;
}

void wire_buf_int( wire_buf* buf, int64_t value ) {
	char chunk[ 24 ];
	wire_buf_lit( buf, chunk, int_text( chunk, value ) );
}

void wire_buf_float( wire_buf* buf, double value ) {
	char chunk[ 64 ];
	int len = wire_float_format( chunk, sizeof chunk, value );
	wire_buf_lit( buf, chunk, len );
}

void wire_buf_bool( wire_buf* buf, bool value ) {
	if( value ) wire_buf_lit( buf, "true", 4 );
	else wire_buf_lit( buf, "false", 5 );
}

void wire_buf_text( wire_buf* buf, wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	wire_buf_lit( buf, own->bytes, own->len );
}

wire_val wire_buf_done( wire_buf* buf ) {
	wire_val text = wire_text_temp( buf->data ? buf->data : "", buf->len );
	wire_mem_free( buf->data );
	*buf = ( wire_buf ){ 0 };
	return text;
}

wire_val wire_some_new( const wire_type* type, wire_val inner ) {
	wire_retain( type->item, inner );
	wire_some* some = value_alloc( sizeof( wire_some ), type );
	some->value = inner;
	return wire_keep( type, ( wire_val ){ .box = &some->head } );
}

wire_val wire_record_new( const wire_type* type, const wire_val* fields ) {
	wire_record* record = value_alloc( sizeof( wire_record ) + sizeof( wire_val ) * type->fields, type );
	for( int i = 0; i < type->fields; ++i ) {
		wire_retain( type->field_types[ i ], fields[ i ] );
		record->fields[ i ] = fields[ i ];
	}
	return wire_keep( type, ( wire_val ){ .box = &record->head } );
}

wire_val wire_record_get( wire_val record, int index ) {
	wire_record* own = ( wire_record* ) record.box;
	return own->fields[ index ];
}

struct wire_store {
	int64_t rc;
	const wire_type* item;
	int64_t used;
	int64_t cap;
	wire_val items[];
};

static size_t store_size( int64_t cap ) {
	return sizeof( wire_store ) + sizeof( wire_val ) * cap;
}

static wire_store* store_new( const wire_type* item, int64_t cap ) {
	wire_store* store = box_alloc( store_size( cap ) );
	store->rc = 1;
	store->item = item;
	store->cap = cap;
	return store;
}

static void store_release( wire_store* store ) {
	if( !store || --store->rc > 0 ) return;
	if( boxed( store->item ) ) {
		for( int64_t i = 0; i < store->used; ++i ) wire_release( store->item, store->items[ i ] );
	}
	box_free( store, store_size( store->cap ) );
}

static wire_list* list_out( wire_list_builder* builder ) {
	return ( wire_list* ) scope.items[ builder->slot ].value.box;
}

static void list_reserve( wire_list_builder* builder, wire_list* out, int64_t extra ) {
	wire_store* store = out->store;
	int64_t need = out->len + extra;
	if( store && store->used == out->len && need <= store->cap ) return;

	int64_t cap = store ? store->cap * 2 : builder->cap;
	if( cap < need ) cap = need;
	if( cap < 4 ) cap = 4;

	if( store && store->rc == 1 ) {
		for( int64_t i = out->len; i < store->used; ++i ) wire_release( store->item, store->items[ i ] );
		store->used = out->len;
		store = pool_grow( store, store_size( store->cap ), store_size( cap ) );
		store->cap = cap;
	} else {
		wire_store* next = store_new( builder->type->item, cap );
		if( out->len ) {
			memcpy( next->items, out->items, sizeof( wire_val ) * out->len );
			if( boxed( next->item ) ) {
				for( int64_t i = 0; i < out->len; ++i ) wire_retain( next->item, next->items[ i ] );
			}
		}
		next->used = out->len;
		store_release( store );
		store = next;
	}

	out->store = store;
	out->items = store->items;
}

static void list_share( wire_list* out, wire_list* own, int64_t len ) {
	own->store->rc += 1;
	out->store = own->store;
	out->items = own->items;
	out->len = len;
}

void wire_list_begin_cap( wire_list_builder* builder, const wire_type* type, int64_t cap ) {
	wire_list* list = value_alloc( sizeof( wire_list ), type );
	*builder = ( wire_list_builder ){ type, hold( type, ( wire_val ){ .box = &list->head }, NULL ), cap };
}

void wire_list_begin( wire_list_builder* builder, const wire_type* type ) {
	wire_list_begin_cap( builder, type, 4 );
}

void wire_list_run( wire_list_builder* builder, wire_val list, int64_t from, int64_t to ) {
	if( to <= from ) return;
	wire_list* own = ( wire_list* ) list.box;
	wire_list* out = list_out( builder );
	if( !out->len && !from && !out->store ) {
		list_share( out, own, to );
		return;
	}
	int64_t count = to - from;
	list_reserve( builder, out, count );
	memcpy( out->items + out->len, own->items + from, sizeof( wire_val ) * count );
	if( boxed( builder->type->item ) ) {
		for( int64_t i = from; i < to; ++i ) wire_retain( builder->type->item, own->items[ i ] );
	}
	out->len += count;
	out->store->used = out->len;
}

wire_val wire_list_same( const wire_type* type, wire_val list ) {
	wire_retain( type, list );
	return wire_keep( type, list );
}

wire_val wire_list_at( const wire_type* type, wire_val list, int64_t at ) {
	if( at < 0 ) return ( wire_val ){ .box = NULL };
	wire_list* own = ( wire_list* ) list.box;
	if( type->item->kind == WIRE_MAYBE ) return own->items[ at ];
	return wire_some_new( type, own->items[ at ] );
}

wire_val wire_list_upsert_at( const wire_type* type, wire_val list, int64_t at, wire_val value ) {
	wire_list* own = ( wire_list* ) list.box;
	if( at >= 0 && wire_eq( type->item, own->items[ at ], value ) ) return wire_list_same( type, list );
	wire_list_builder builder;
	wire_list_begin_cap( &builder, type, own->len + ( at < 0 ) );
	if( at < 0 ) {
		wire_list_run( &builder, list, 0, own->len );
		wire_list_add( &builder, value );
	} else {
		wire_list_run( &builder, list, 0, at );
		wire_list_add( &builder, value );
		wire_list_run( &builder, list, at + 1, own->len );
	}
	return wire_list_end( &builder );
}

bool wire_list_alone( const wire_type* type, wire_val list, bool own ) {
	wire_list* items = ( wire_list* ) list.box;
	if( !own || items->head.rc != 1 || items->head.type != type ) return false;
	return items->store && items->store->rc == 1 && items->store->used == items->len;
}

void wire_list_cut( wire_val list, int64_t len ) {
	wire_list* items = ( wire_list* ) list.box;
	items->len = len;
	items->store->used = len;
	items->hash = 0;
}

wire_val wire_list_upsert_at_own( const wire_type* type, wire_val list, int64_t at, wire_val value, bool own ) {
	if( !wire_list_alone( type, list, own ) ) return wire_list_upsert_at( type, list, at, value );
	wire_list* items = ( wire_list* ) list.box;

	if( at >= 0 ) {
		if( wire_eq( type->item, items->items[ at ], value ) ) return list;
		wire_retain( type->item, value );
		wire_release( type->item, items->items[ at ] );
		items->items[ at ] = value;
		items->hash = 0;
		return list;
	}

	wire_store* store = items->store;
	if( store->cap == items->len ) {
		int64_t cap = store->cap * 2;
		store = pool_grow( store, store_size( store->cap ), store_size( cap ) );
		store->cap = cap;
		items->store = store;
		items->items = store->items;
	}

	wire_retain( type->item, value );
	items->items[ items->len ] = value;
	wire_list_cut( list, items->len + 1 );
	return list;
}

void wire_list_add( wire_list_builder* builder, wire_val item ) {
	wire_list* list = list_out( builder );
	list_reserve( builder, list, 1 );
	wire_retain( builder->type->item, item );
	list->items[ list->len++ ] = item;
	list->store->used = list->len;
}

void wire_list_add_all( wire_list_builder* builder, wire_val list ) {
	wire_list_run( builder, list, 0, ( ( wire_list* ) list.box )->len );
}

wire_val wire_list_end( wire_list_builder* builder ) {
	return scope.items[ builder->slot ].value;
}

static wire_val key_of( wire_obj* owner, const wire_member* member, wire_val item ) {
	if( !member->pure ) return wire_read( owner, member, &item, NULL );
	wire_val out;
	member->calc( owner, &item, NULL, &out );
	return out;
}

wire_val wire_list_map( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member ) {
	wire_list* own = ( wire_list* ) list.box;
	wire_list_builder builder;
	wire_list_begin( &builder, type );
	for( int64_t i = 0; i < own->len; ++i ) wire_list_add( &builder, key_of( owner, member, own->items[ i ] ) );
	return wire_list_end( &builder );
}

static bool key_match( wire_obj* owner, const wire_member* member, wire_val item, wire_val key ) {
	wire_val own = key_of( owner, member, item );
	switch( member->type->kind ) {
		case WIRE_INT: return own.i == key.i;
		case WIRE_BOOL: return own.b == key.b;
		case WIRE_OBJECT: return own.obj == key.obj;
		default: return wire_eq( member->type, own, key );
	}
}

wire_val wire_list_find( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member, wire_val key ) {
	wire_list* own = ( wire_list* ) list.box;
	const wire_type* item = type->item;

	for( int64_t i = 0; i < own->len; ++i ) {
		if( !key_match( owner, member, own->items[ i ], key ) ) continue;
		if( item->kind == WIRE_MAYBE ) return own->items[ i ];
		return wire_some_new( type, own->items[ i ] );
	}

	return ( wire_val ){ .box = NULL };
}

wire_val wire_list_upsert( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member, wire_val key, wire_val value ) {
	wire_list* own = ( wire_list* ) list.box;

	for( int64_t i = 0; i < own->len; ++i ) {
		if( !key_match( owner, member, own->items[ i ], key ) ) continue;
		if( !wire_eq( type->item, own->items[ i ], value ) ) break;
		wire_retain( type, list );
		return wire_keep( type, list );
	}

	wire_list_builder builder;
	wire_list_begin( &builder, type );
	bool found = false;

	for( int64_t i = 0; i < own->len; ++i ) {
		wire_val item = own->items[ i ];
		if( !found && key_match( owner, member, item, key ) ) {
			found = true;
			item = value;
		}
		wire_list_add( &builder, item );
	}

	if( !found ) wire_list_add( &builder, value );

	return wire_list_end( &builder );
}

wire_val wire_list_drop( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member, wire_val key ) {
	wire_list* own = ( wire_list* ) list.box;
	wire_list_builder builder;
	wire_list_begin( &builder, type );

	for( int64_t i = 0; i < own->len; ++i ) {
		if( key_match( owner, member, own->items[ i ], key ) ) continue;
		wire_list_add( &builder, own->items[ i ] );
	}

	return wire_list_end( &builder );
}

int64_t wire_list_index( wire_val list, wire_obj* owner, const wire_member* member, wire_val key ) {
	wire_list* own = ( wire_list* ) list.box;
	for( int64_t i = 0; i < own->len; ++i ) {
		if( key_match( owner, member, own->items[ i ], key ) ) return i;
	}
	return -1;
}

static int key_cmp( const wire_type* type, wire_val left, wire_val right ) {
	switch( type->kind ) {
		case WIRE_INT: return left.i < right.i ? -1 : left.i > right.i;
		case WIRE_FLOAT: return left.f < right.f ? -1 : left.f > right.f;
		case WIRE_TEXT: return wire_text_cmp( left, right );
		default: wire_panic( "unsortable key" );
	}
	return 0;
}

wire_val wire_list_sort( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member ) {
	wire_list* own = ( wire_list* ) list.box;
	int64_t len = own->len;
	wire_val* keys = wire_grow( NULL, sizeof( wire_val ) * ( len + 1 ) );
	int64_t* order = wire_grow( NULL, sizeof( int64_t ) * ( len + 1 ) );
	hold( NULL, ( wire_val ){ 0 }, keys );
	hold( NULL, ( wire_val ){ 0 }, order );

	for( int64_t i = 0; i < len; ++i ) {
		keys[ i ] = key_of( owner, member, own->items[ i ] );
		order[ i ] = i;
	}

	for( int64_t i = 1; i < len; ++i ) {
		int64_t current = order[ i ];
		int64_t j = i;
		while( j > 0 && key_cmp( member->type, keys[ order[ j - 1 ] ], keys[ current ] ) > 0 ) {
			order[ j ] = order[ j - 1 ];
			j -= 1;
		}
		order[ j ] = current;
	}

	wire_list_builder builder;
	wire_list_begin( &builder, type );
	for( int64_t i = 0; i < len; ++i ) wire_list_add( &builder, own->items[ order[ i ] ] );

	return wire_list_end( &builder );
}

wire_val wire_list_fold( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member, wire_val init ) {
	wire_list* own = ( wire_list* ) list.box;
	wire_retain( type, init );
	int slot = hold( type, init, NULL );
	int mark = scope.len;
	wire_box* owned = wire_owned;

	for( int64_t i = 0; i < own->len; ++i ) {
		wire_val acc = scope.items[ slot ].value;
		wire_val keys[ 2 ] = { acc, own->items[ i ] };
		wire_val next;
		if( member->pure ) {
			wire_owned = boxed( type ) ? acc.box : NULL;
			member->calc( owner, keys, NULL, &next );
		} else next = wire_read( owner, member, keys, NULL );
		wire_retain( type, next );
		scope_end( mark );
		wire_release( type, acc );
		scope.items[ slot ].value = next;
	}

	wire_owned = owned;
	return scope.items[ slot ].value;
}

wire_val wire_list_sum( wire_val list ) {
	wire_list* own = ( wire_list* ) list.box;
	if( own->head.type->item->kind == WIRE_FLOAT ) {
		double sum = 0;
		for( int64_t i = 0; i < own->len; ++i ) sum += own->items[ i ].f;
		return ( wire_val ){ .f = sum };
	}
	int64_t sum = 0;
	for( int64_t i = 0; i < own->len; ++i ) sum += own->items[ i ].i;
	return ( wire_val ){ .i = sum };
}

wire_val wire_list_get( const wire_type* type, wire_val list, int64_t index ) {
	wire_list* own = ( wire_list* ) list.box;
	if( index < 0 || index >= own->len ) return ( wire_val ){ .box = NULL };
	if( own->head.type->item->kind == WIRE_MAYBE ) return own->items[ index ];
	return wire_some_new( type, own->items[ index ] );
}

wire_val wire_list_item( wire_val list, int64_t index, const char* where ) {
	wire_list* own = ( wire_list* ) list.box;
	int64_t at = index < 0 ? own->len + index : index;
	if( at >= 0 && at < own->len ) return own->items[ at ];
	wire_buf buf = { 0 };
	wire_buf_lit( &buf, "Index ", 6 );
	wire_buf_int( &buf, index );
	wire_buf_lit( &buf, " out of ", 8 );
	wire_buf_int( &buf, own->len );
	wire_buf_lit( &buf, " items", 6 );
	wire_fail( wire_buf_done( &buf ), where );
}

int64_t wire_list_size( wire_val list ) {
	return ( ( wire_list* ) list.box )->len;
}

wire_val wire_list_join( wire_val list, wire_val separator ) {
	wire_list* own = ( wire_list* ) list.box;
	wire_buf buf = { 0 };
	for( int64_t i = 0; i < own->len; ++i ) {
		if( i ) wire_buf_text( &buf, separator );
		wire_buf_text( &buf, own->items[ i ] );
	}
	return wire_buf_done( &buf );
}

typedef enum { FRESH, DOUBT, STALE } wire_state;

typedef enum { NODE_ATOM, NODE_OBJ, NODE_TASK } wire_node_kind;

typedef struct {
	union {
		wire_id* items;
		wire_id one;
	};
	int len;
	int cap;
} wire_ids;

typedef struct {
	uint32_t idx;
	uint32_t back;
} wire_link;

typedef struct {
	union {
		wire_link* items;
		wire_link one;
	};
	int len;
	int cap;
} wire_links;

typedef struct {
	uint32_t gen;
	int32_t map;
	int32_t kids_gone;
	uint8_t kind;
	uint8_t state;
	bool alive;
	bool busy;
	bool solid;
	bool root;
	bool waiting;
	bool has_owner;
	bool has_value;
	bool failed;
	wire_id owner;
	wire_ids kids;
	wire_links pubs;
	wire_links subs;
	wire_obj* obj;
	const wire_member* member;
	wire_val* keys;
	wire_val key;
	wire_val value;
} wire_node;

static const wire_id none = { UINT32_MAX, 0 };

enum { PAGE_BITS = WIRE_PAGE_BITS, PAGE_SIZE = 1 << PAGE_BITS };

static struct {
	wire_node** pages;
	uint32_t len;
	uint32_t cap;
	uint32_t* free;
	uint32_t free_len;
	uint32_t free_cap;
	wire_id current;
	wire_frame* frame;
	wire_val fault;
	const char* fault_where;
	wire_ids touched;
	wire_ids orphans;
	wire_ids spare;
	wire_ids marks;
	wire_obj** garbage;
	int garbage_len;
	int garbage_cap;
} rt = { .current = { UINT32_MAX, 0 } };

static wire_node* slot_of( uint32_t idx ) {
	return &rt.pages[ idx >> PAGE_BITS ][ idx & ( PAGE_SIZE - 1 ) ];
}

static bool same( wire_id left, wire_id right ) {
	return left.idx == right.idx && left.gen == right.gen;
}

static wire_node* get( wire_id id ) {
	if( id.idx >= rt.len ) return NULL;
	wire_node* node = slot_of( id.idx );
	if( !node->alive || node->gen != id.gen ) return NULL;
	return node;
}

static wire_node* node_of( wire_id id ) {
	wire_node* node = get( id );
	if( !node ) wire_panic( "access to destroyed node" );
	return node;
}

static wire_id* ids_at( wire_ids* ids ) {
	return ids->cap ? ids->items : &ids->one;
}

static void ids_push( wire_ids* ids, wire_id id ) {
	if( !ids->cap ) {
		if( !ids->len ) {
			ids->one = id;
			ids->len = 1;
			return;
		}
		wire_id one = ids->one;
		ids->items = wire_grow( NULL, sizeof( wire_id ) * 4 );
		ids->items[ 0 ] = one;
		ids->cap = 4;
	} else if( ids->len == ids->cap ) {
		ids->cap = ids->cap * 2;
		ids->items = wire_grow( ids->items, sizeof( wire_id ) * ids->cap );
	}
	ids->items[ ids->len++ ] = id;
}

static wire_ids ids_take( wire_ids* ids ) {
	wire_ids taken = *ids;
	*ids = ( wire_ids ){ 0 };
	return taken;
}

static wire_link* links_at( wire_links* links ) {
	return links->cap ? links->items : &links->one;
}

static void links_push( wire_links* links, wire_link link ) {
	if( !links->cap ) {
		if( !links->len ) {
			links->one = link;
			links->len = 1;
			return;
		}
		wire_link one = links->one;
		links->items = wire_grow( NULL, sizeof( wire_link ) * 4 );
		links->items[ 0 ] = one;
		links->cap = 4;
	} else if( links->len == links->cap ) {
		links->cap = links->cap * 2;
		links->items = wire_grow( links->items, sizeof( wire_link ) * links->cap );
	}
	links->items[ links->len++ ] = link;
}

static bool links_has( wire_links* links, wire_id id ) {
	wire_link* items = links_at( links );
	for( int i = 0; i < links->len; ++i ) if( items[ i ].idx == id.idx ) return true;
	return false;
}

static wire_id link_id( wire_link link ) {
	return ( wire_id ){ link.idx, slot_of( link.idx )->gen };
}

static wire_links links_take( wire_links* links ) {
	wire_links taken = *links;
	*links = ( wire_links ){ 0 };
	return taken;
}

static void subs_cut( wire_node* pub, uint32_t at ) {
	wire_link* items = links_at( &pub->subs );
	wire_link last = items[ --pub->subs.len ];
	if( at == ( uint32_t ) pub->subs.len ) return;
	items[ at ] = last;
	links_at( &slot_of( last.idx )->pubs )[ last.back ].back = at;
}

static void pubs_cut( wire_node* sub, uint32_t at ) {
	wire_link* items = links_at( &sub->pubs );
	wire_link last = items[ --sub->pubs.len ];
	if( at == ( uint32_t ) sub->pubs.len ) return;
	items[ at ] = last;
	links_at( &slot_of( last.idx )->subs )[ last.back ].back = at;
}

static void ids_free( wire_ids* ids ) {
	if( ids->cap ) wire_mem_free( ids->items );
	*ids = ( wire_ids ){ 0 };
}

static void touch( wire_id id ) {
	ids_push( &rt.touched, id );
}

static void orphan( wire_id id ) {
	ids_push( &rt.orphans, id );
}

static wire_id alloc( wire_node_kind kind, const wire_id* owner, bool root ) {
	uint32_t idx;

	if( rt.free_len ) {
		idx = rt.free[ --rt.free_len ];
	} else {
		if( rt.len == rt.cap ) {
			uint32_t pages = rt.cap >> PAGE_BITS;
			rt.pages = wire_grow( rt.pages, sizeof( wire_node* ) * ( pages + 1 ) );
			rt.pages[ pages ] = wire_grow( NULL, sizeof( wire_node ) * PAGE_SIZE );
			rt.cap += PAGE_SIZE;
		}
		idx = rt.len++;
		*slot_of( idx ) = ( wire_node ){ 0 };
	}

	wire_node* slot = slot_of( idx );
	uint32_t gen = slot->gen;
	wire_ids kids = slot->kids;
	wire_links pubs = slot->pubs;
	wire_links subs = slot->subs;
	*slot = ( wire_node ){ .gen = gen, .alive = true, .kind = kind, .state = STALE, .root = root, .map = -1, .kids = kids, .pubs = pubs, .subs = subs };
	wire_id id = { idx, gen };

	if( owner && get( *owner ) ) {
		slot->has_owner = true;
		slot->owner = *owner;
		ids_push( &node_of( *owner )->kids, id );
	} else if( !root ) {
		orphan( id );
	}

	return id;
}

static void track( wire_id dep, wire_node* node ) {
	wire_id sub = rt.current;
	wire_node* reader = get( sub );
	if( !reader ) return;
	if( same( sub, dep ) ) return;
	wire_links* pubs = &reader->pubs;
	wire_links* subs = &node->subs;
	bool linked = subs->len < pubs->len ? links_has( subs, sub ) : links_has( pubs, dep );
	if( linked ) return;
	links_push( pubs, ( wire_link ){ dep.idx, ( uint32_t ) subs->len } );
	links_push( subs, ( wire_link ){ sub.idx, ( uint32_t ) pubs->len - 1 } );
}

static void mark_subs( wire_node* first ) {
	wire_ids* stack = &rt.marks;
	stack->len = 0;
	for( int i = 0; i < first->subs.len; ++i ) {
		wire_link link = links_at( &first->subs )[ i ];
		if( slot_of( link.idx )->state == FRESH ) ids_push( stack, ( wire_id ){ link.idx, 0 } );
	}

	while( stack->len ) {
		wire_node* node = slot_of( ids_at( stack )[ --stack->len ].idx );
		if( node->state != FRESH ) continue;
		node->state = DOUBT;
		for( int i = 0; i < node->subs.len; ++i ) {
			wire_link link = links_at( &node->subs )[ i ];
			if( slot_of( link.idx )->state == FRESH ) ids_push( stack, ( wire_id ){ link.idx, 0 } );
		}
	}
}

static void mark_node( wire_node* first ) {
	if( first->state == STALE ) return;
	wire_state was = first->state;
	first->state = STALE;
	if( was == FRESH && first->subs.len ) mark_subs( first );
}

static void mark( wire_id start ) {
	wire_node* first = get( start );
	if( first ) mark_node( first );
}

static void leave_pubs( wire_links* pubs ) {
	for( int i = 0; i < pubs->len; ++i ) {
		wire_link link = links_at( pubs )[ i ];
		wire_node* dep = slot_of( link.idx );
		subs_cut( dep, link.back );
		if( !dep->subs.len ) touch( link_id( link ) );
	}
}

static void unlink_pubs( wire_id id ) {
	wire_links* pubs = &node_of( id )->pubs;
	leave_pubs( pubs );
	pubs->len = 0;
}

static void adopt( wire_id owner, wire_id kid ) {
	wire_node* node = get( kid );
	if( !node || node->has_owner || node->root ) return;
	node->has_owner = true;
	node->owner = owner;
	ids_push( &node_of( owner )->kids, kid );
}

static void destroy( wire_id id );

static void release_kids( wire_id id, const wire_id* keep ) {
	wire_node* host = node_of( id );
	if( !host->kids.len && !keep ) {
		host->kids_gone = 0;
		return;
	}
	wire_ids kids = ids_take( &host->kids );
	host->kids_gone = 0;
	bool kept = false;
	for( int i = 0; i < kids.len; ++i ) {
		if( keep && same( *keep, ids_at( &kids )[ i ] ) ) kept = true;
		else destroy( ids_at( &kids )[ i ] );
	}
	wire_node* node = node_of( id );
	if( node->kids.len || node->kids.cap ) ids_free( &kids );
	else {
		kids.len = 0;
		node->kids = kids;
	}
	if( kept ) ids_push( &node->kids, *keep );
}

enum { SLOT_EMPTY = -1, SLOT_GONE = -2 };

static uint64_t mix( uint64_t hash, uint64_t value ) {
	hash ^= value + 0x9e3779b97f4a7c15ull + ( hash << 6 ) + ( hash >> 2 );
	return hash;
}

static uint64_t hash_of( const wire_type* type, wire_val value ) {
	switch( type->kind ) {

		case WIRE_VOID: return 0;
		case WIRE_INT: return ( uint64_t ) value.i * 0x9e3779b97f4a7c15ull;
		case WIRE_BOOL: return value.b;
		case WIRE_OBJECT: return ( uint64_t ) ( uintptr_t ) value.obj * 0x9e3779b97f4a7c15ull;

		case WIRE_FLOAT: {
			double f = value.f == 0 ? 0 : value.f;
			uint64_t bits;
			memcpy( &bits, &f, sizeof bits );
			return bits * 0x9e3779b97f4a7c15ull;
		}

		case WIRE_TEXT: {
			wire_text* text = ( wire_text* ) value.box;
			if( text->hash ) return text->hash;
			uint64_t hash = 1469598103934665603ull;
			for( int64_t i = 0; i < text->len; ++i ) hash = ( hash ^ ( uint8_t ) text->bytes[ i ] ) * 1099511628211ull;
			return text->hash = hash | 1;
		}

		case WIRE_LIST: {
			wire_list* list = ( wire_list* ) value.box;
			if( list->hash ) return list->hash;
			uint64_t hash = ( uint64_t ) list->len;
			for( int64_t i = 0; i < list->len; ++i ) hash = mix( hash, hash_of( type->item, list->items[ i ] ) );
			return list->hash = hash | 1;
		}

		case WIRE_MAYBE: {
			if( !value.box ) return 0x51ed270b27a5ull;
			return mix( 1, hash_of( type->item, ( ( wire_some* ) value.box )->value ) );
		}

		case WIRE_DICT: {
			wire_dict* dict = ( wire_dict* ) value.box;
			return mix( ( uint64_t ) dict->len + 0xd1c7ull, dict->sum );
		}

		case WIRE_RECORD: {
			wire_record* record = ( wire_record* ) value.box;
			if( record->hash ) return record->hash;
			uint64_t hash = ( uint64_t ) type->fields;
			for( int i = 0; i < type->fields; ++i ) hash = mix( hash, hash_of( type->field_types[ i ], record->fields[ i ] ) );
			return record->hash = hash | 1;
		}

	}

	return 0;
}

static uint64_t dict_pair_hash( const wire_type* type, uint64_t key_hash, wire_val value ) {
	return mix( key_hash, hash_of( type->item, value ) );
}

static wire_val dict_box( const wire_type* type, wire_hamt* root, int64_t len, uint64_t sum ) {
	wire_dict* dict = value_alloc( sizeof( wire_dict ), type );
	dict->len = len;
	dict->sum = sum;
	dict->root = root;
	return wire_keep( type, ( wire_val ){ .box = &dict->head } );
}

static wire_val dict_same( const wire_type* type, wire_val dict, wire_hamt* root ) {
	wire_hamt_release( type, root );
	wire_retain( type, dict );
	return wire_keep( type, dict );
}

static bool dict_eq( const wire_type* type, wire_val left, wire_val right ) {
	if( left.box == right.box ) return true;
	wire_dict* a = ( wire_dict* ) left.box;
	wire_dict* b = ( wire_dict* ) right.box;
	if( a->len != b->len || a->sum != b->sum ) return false;
	return wire_hamt_eq( type, a->root, b->root );
}

static void dict_put( const wire_type* type, wire_hamt** root, int64_t* len, uint64_t* sum, wire_val key, wire_val value ) {
	uint64_t hash = hash_of( type->field_types[ 0 ], key );
	wire_hamt_change change;
	wire_val old;
	wire_hamt* next = wire_hamt_set( type, *root, hash, key, value, &change, &old );
	if( change == WIRE_HAMT_REPLACED ) *sum -= dict_pair_hash( type, hash, old );
	if( change != WIRE_HAMT_SAME ) *sum += dict_pair_hash( type, hash, value );
	if( change == WIRE_HAMT_ADDED ) *len += 1;
	wire_hamt_release( type, *root );
	*root = next;
}

wire_val wire_dict_new( const wire_type* type, const wire_val* pairs, int64_t count ) {
	wire_hamt* root = NULL;
	int64_t len = 0;
	uint64_t sum = 0;
	for( int64_t i = 0; i < count; ++i ) dict_put( type, &root, &len, &sum, pairs[ 2 * i ], pairs[ 2 * i + 1 ] );
	return dict_box( type, root, len, sum );
}

wire_val wire_dict_get( const wire_type* type, wire_val dict, wire_val key ) {
	wire_dict* own = ( wire_dict* ) dict.box;
	const wire_type* dict_type = own->head.type;
	const wire_val* found = wire_hamt_get( dict_type, own->root, hash_of( dict_type->field_types[ 0 ], key ), key );
	if( !found ) return ( wire_val ){ .box = NULL };
	if( dict_type->item->kind == WIRE_MAYBE ) return *found;
	return wire_some_new( type, *found );
}

wire_val wire_dict_set( const wire_type* type, wire_val dict, wire_val key, wire_val value ) {
	wire_dict* own = ( wire_dict* ) dict.box;
	wire_hamt* root = own->root;
	int64_t len = own->len;
	uint64_t sum = own->sum;
	wire_hamt_retain( root );
	dict_put( type, &root, &len, &sum, key, value );
	if( root == own->root ) return dict_same( type, dict, root );
	return dict_box( type, root, len, sum );
}

wire_val wire_dict_drop( const wire_type* type, wire_val dict, wire_val key ) {
	wire_dict* own = ( wire_dict* ) dict.box;
	uint64_t hash = hash_of( type->field_types[ 0 ], key );
	wire_hamt_change change;
	wire_val old;
	wire_hamt* root = wire_hamt_drop( type, own->root, hash, key, &change, &old );
	if( change == WIRE_HAMT_SAME ) return dict_same( type, dict, root );
	return dict_box( type, root, own->len - 1, own->sum - dict_pair_hash( type, hash, old ) );
}

static bool dict_alone( const wire_type* type, wire_dict* dict, bool own ) {
	if( !own || dict->head.rc != 1 ) return false;
	if( dict->head.type == type ) return true;
	if( dict->len ) return false;
	dict->head.type = type;
	return true;
}

wire_val wire_dict_set_own( const wire_type* type, wire_val dict, wire_val key, wire_val value, bool own ) {
	wire_dict* box = ( wire_dict* ) dict.box;
	if( !dict_alone( type, box, own ) ) return wire_dict_set( type, dict, key, value );

	uint64_t hash = hash_of( type->field_types[ 0 ], key );
	wire_hamt_change change;
	wire_val old;
	box->root = wire_hamt_set_own( type, box->root, hash, key, value, &change, &old );
	if( change == WIRE_HAMT_REPLACED ) {
		box->sum -= dict_pair_hash( type, hash, old );
		wire_release( type->item, old );
	}
	if( change != WIRE_HAMT_SAME ) box->sum += dict_pair_hash( type, hash, value );
	if( change == WIRE_HAMT_ADDED ) box->len += 1;
	return dict;
}

wire_val wire_dict_drop_own( const wire_type* type, wire_val dict, wire_val key, bool own ) {
	wire_dict* box = ( wire_dict* ) dict.box;
	if( !dict_alone( type, box, own ) ) return wire_dict_drop( type, dict, key );

	uint64_t hash = hash_of( type->field_types[ 0 ], key );
	wire_hamt_change change;
	wire_val old;
	box->root = wire_hamt_drop_own( type, box->root, hash, key, &change, &old );
	if( change == WIRE_HAMT_SAME ) return dict;
	box->sum -= dict_pair_hash( type, hash, old );
	box->len -= 1;
	wire_release( type->item, old );
	return dict;
}

int64_t wire_dict_size( wire_val dict ) {
	return ( ( wire_dict* ) dict.box )->len;
}

wire_val wire_dict_keys( const wire_type* type, wire_val dict ) {
	wire_dict* own = ( wire_dict* ) dict.box;
	const wire_type* key_type = type->item;
	int64_t len = own->len;

	wire_val* keys = wire_grow( NULL, sizeof( wire_val ) * 2 * ( len + 1 ) );
	wire_val* spare = wire_grow( NULL, sizeof( wire_val ) * 2 * ( len + 1 ) );
	wire_hamt_pairs( own->root, spare );
	for( int64_t i = 0; i < len; ++i ) keys[ i ] = spare[ 2 * i ];

	for( int64_t width = 1; width < len; width *= 2 ) {
		for( int64_t from = 0; from < len; from += 2 * width ) {
			int64_t middle = from + width < len ? from + width : len;
			int64_t end = from + 2 * width < len ? from + 2 * width : len;
			int64_t left = from, right = middle, out = from;
			while( left < middle && right < end ) spare[ out++ ] = key_cmp( key_type, keys[ right ], keys[ left ] ) < 0 ? keys[ right++ ] : keys[ left++ ];
			while( left < middle ) spare[ out++ ] = keys[ left++ ];
			while( right < end ) spare[ out++ ] = keys[ right++ ];
		}
		wire_val* swap = keys;
		keys = spare;
		spare = swap;
	}

	wire_list_builder builder;
	wire_list_begin( &builder, type );
	for( int64_t i = 0; i < len; ++i ) wire_list_add( &builder, keys[ i ] );
	wire_mem_free( keys );
	wire_mem_free( spare );
	return wire_list_end( &builder );
}

static bool key_scalar( const wire_member* member ) {
	return member->keys == 1 && ( member->key_types[ 0 ]->kind == WIRE_INT || member->key_types[ 0 ]->kind == WIRE_OBJECT );
}

static uint64_t keys_hash( const wire_member* member, const wire_val* keys ) {
	if( key_scalar( member ) ) return mix( 0, ( member->key_types[ 0 ]->kind == WIRE_INT ? ( uint64_t ) keys[ 0 ].i : ( uint64_t ) ( uintptr_t ) keys[ 0 ].obj ) * 0x9e3779b97f4a7c15ull );
	uint64_t hash = 0;
	for( int i = 0; i < member->keys; ++i ) hash = mix( hash, hash_of( member->key_types[ i ], keys[ i ] ) );
	return hash;
}

static bool keys_eq( const wire_member* member, const wire_val* left, const wire_val* right );

static void index_put( wire_map* map, uint64_t hash, int entry ) {
	int mask = map->index_cap - 1;
	for( int i = ( int ) ( hash & mask ); ; i = ( i + 1 ) & mask ) {
		if( map->index[ i ] >= 0 ) continue;
		if( map->index[ i ] == SLOT_EMPTY ) map->index_used += 1;
		map->index[ i ] = entry;
		return;
	}
}

static void index_rebuild( wire_map* map, const wire_member* member, int cap ) {
	wire_mem_free( map->index );
	map->index = wire_mem_alloc( sizeof( int32_t ) * cap );
	for( int i = 0; i < cap; ++i ) map->index[ i ] = SLOT_EMPTY;
	map->index_cap = cap;
	map->index_used = 0;
	for( int i = 0; i < map->len; ++i ) index_put( map, keys_hash( member, map->items[ i ].keys ), i );
}

static int index_slot( wire_map* map, const wire_member* member, const wire_val* keys, int entry ) {
	if( !map->index_cap ) return -1;
	int mask = map->index_cap - 1;
	for( int i = ( int ) ( keys_hash( member, keys ) & mask ); ; i = ( i + 1 ) & mask ) {
		int32_t slot = map->index[ i ];
		if( slot == SLOT_EMPTY ) return -1;
		if( slot < 0 ) continue;
		if( entry >= 0 ? slot == entry : keys_eq( member, map->items[ slot ].keys, keys ) ) return i;
	}
}

static int map_find( wire_map* map, const wire_member* member, const wire_val* keys ) {
	int i = index_slot( map, member, keys, -1 );
	return i < 0 ? -1 : map->index[ i ];
}

static void map_add( wire_map* map, const wire_member* member, wire_entry entry ) {
	if( map->len == map->cap ) {
		map->cap = map->cap * 2 + 4;
		map->items = wire_grow( map->items, sizeof( wire_entry ) * map->cap );
	}
	map->items[ map->len ] = entry;
	if( ( map->index_used + 1 ) * 2 > map->index_cap ) {
		int cap = 16;
		while( cap < ( map->len + 1 ) * 4 ) cap *= 2;
		map->len += 1;
		index_rebuild( map, member, cap );
		return;
	}
	index_put( map, keys_hash( member, entry.keys ), map->len );
	map->len += 1;
}

static void map_remove( wire_obj* obj, int map, const wire_member* member, wire_id atom, const wire_val* keys ) {
	wire_map* own = &obj->maps[ map ];
	int entry = map_find( own, member, keys );
	if( entry < 0 || !same( own->items[ entry ].atom, atom ) ) return;

	own->index[ index_slot( own, member, keys, entry ) ] = SLOT_GONE;

	int last = own->len - 1;
	if( entry != last ) {
		own->index[ index_slot( own, member, own->items[ last ].keys, last ) ] = entry;
		own->items[ entry ] = own->items[ last ];
	}
	own->len -= 1;

	if( ( own->index_used - own->len ) * 4 > own->index_cap ) index_rebuild( own, member, own->index_cap );
}

typedef struct {
	uint32_t idx;
	wire_val error;
	const char* where;
} wire_fault;

static struct {
	wire_fault* items;
	uint32_t cap;
	uint32_t len;
} faults;

static uint32_t fault_home( uint32_t idx ) {
	return ( idx * 2654435761u ) & ( faults.cap - 1 );
}

static wire_fault* fault_of( uint32_t idx ) {
	for( uint32_t h = fault_home( idx ); faults.items[ h ].idx != UINT32_MAX; h = ( h + 1 ) & ( faults.cap - 1 ) ) {
		if( faults.items[ h ].idx == idx ) return &faults.items[ h ];
	}
	return NULL;
}

static void fault_place( wire_fault fault ) {
	uint32_t h = fault_home( fault.idx );
	while( faults.items[ h ].idx != UINT32_MAX ) h = ( h + 1 ) & ( faults.cap - 1 );
	faults.items[ h ] = fault;
}

static void fault_put( uint32_t idx, wire_val error, const char* where ) {
	if( ( faults.len + 1 ) * 2 > faults.cap ) {
		wire_fault* old = faults.items;
		uint32_t cap = faults.cap;
		faults.cap = cap ? cap * 2 : 16;
		faults.items = wire_grow( NULL, sizeof( wire_fault ) * faults.cap );
		for( uint32_t i = 0; i < faults.cap; ++i ) faults.items[ i ].idx = UINT32_MAX;
		for( uint32_t i = 0; i < cap; ++i ) if( old[ i ].idx != UINT32_MAX ) fault_place( old[ i ] );
		wire_mem_free( old );
	}
	fault_place( ( wire_fault ){ idx, error, where } );
	faults.len += 1;
}

static void fault_drop( uint32_t idx ) {
	wire_fault* fault = fault_of( idx );
	wire_release( &wire_text_type, fault->error );
	uint32_t mask = faults.cap - 1;
	uint32_t hole = ( uint32_t ) ( fault - faults.items );
	faults.items[ hole ].idx = UINT32_MAX;
	faults.len -= 1;
	for( uint32_t h = ( hole + 1 ) & mask; faults.items[ h ].idx != UINT32_MAX; h = ( h + 1 ) & mask ) {
		wire_fault moved = faults.items[ h ];
		faults.items[ h ].idx = UINT32_MAX;
		fault_place( moved );
	}
}

static void destroy( wire_id id ) {
	wire_node* node = get( id );
	if( !node ) return;

	node->alive = false;
	node->gen += 1;

	wire_node_kind kind = node->kind;
	bool has_owner = node->has_owner;
	wire_id owner = node->owner;
	wire_ids kids = ids_take( &node->kids );
	wire_links pubs = links_take( &node->pubs );
	wire_links subs = links_take( &node->subs );
	wire_obj* obj = node->obj;
	const wire_member* member = node->member;
	wire_val* keys = node->keys;
	int map = node->map;
	bool has_value = node->has_value;
	wire_val value = node->value;
	bool failed = node->failed;

	if( rt.free_len == rt.free_cap ) {
		rt.free_cap = rt.free_cap * 2 + 64;
		rt.free = wire_grow( rt.free, sizeof( uint32_t ) * rt.free_cap );
	}
	rt.free[ rt.free_len++ ] = id.idx;

	if( has_owner ) {
		wire_node* host = get( owner );
		if( host && ++ host->kids_gone * 2 > host->kids.len ) {
			int keep = 0;
			for( int i = 0; i < host->kids.len; ++i ) {
				wire_id kid = ids_at( &host->kids )[ i ];
				if( !same( kid, id ) && get( kid ) ) ids_at( &host->kids )[ keep++ ] = kid;
			}
			host->kids.len = keep;
			host->kids_gone = 0;
		}
	}

	leave_pubs( &pubs );

	for( int i = 0; i < subs.len; ++i ) {
		wire_link link = links_at( &subs )[ i ];
		pubs_cut( slot_of( link.idx ), link.back );
		mark_node( slot_of( link.idx ) );
	}

	for( int i = 0; i < kids.len; ++i ) destroy( ids_at( &kids )[ i ] );

	if( kind == NODE_ATOM ) {
		if( has_value ) wire_release( member->type, value );
		if( failed ) fault_drop( id.idx );
		if( keys ) {
			map_remove( obj, map, member, id, keys );
			for( int i = 0; i < member->keys; ++i ) wire_release( member->key_types[ i ], keys[ i ] );
			if( member->keys > 1 ) wire_mem_free( keys );
		}
	} else if( kind == NODE_OBJ ) {
		obj->dead = true;
		for( int i = 0; i < obj->captured_len; ++i ) wire_release( obj->captured_types[ i ], obj->captured[ i ] );
		wire_pool_free( obj->captured, sizeof( wire_val ) * ( obj->captured_len + 1 ) );
		for( int i = 0; i < obj->cls->maps; ++i ) {
			wire_mem_free( obj->maps[ i ].items );
			wire_mem_free( obj->maps[ i ].index );
		}
		if( rt.garbage_len == rt.garbage_cap ) {
			rt.garbage_cap = rt.garbage_cap * 2 + 16;
			rt.garbage = wire_grow( rt.garbage, sizeof( wire_obj* ) * rt.garbage_cap );
		}
		rt.garbage[ rt.garbage_len++ ] = obj;
	}

	wire_node* slot = slot_of( id.idx );
	kids.len = pubs.len = subs.len = 0;
	slot->kids = kids;
	slot->pubs = pubs;
	slot->subs = subs;
}

static void evict( wire_id id ) {
	wire_node* node = get( id );
	if( !node || node->kind != NODE_ATOM || node->root || node->solid || node->busy || node->subs.len ) return;

	if( node->keys ) {
		destroy( id );
		return;
	}

	unlink_pubs( id );
	release_kids( id, NULL );

	node = node_of( id );
	node->state = STALE;
	node->waiting = false;
	if( node->has_value ) wire_release( node->member->type, node->value );
	node->has_value = false;
	if( node->failed ) fault_drop( id.idx );
	node->failed = false;
}

static void reap( void ) {
	while( rt.touched.len || rt.orphans.len ) {
		wire_ids touched = rt.touched;
		rt.touched = rt.spare;
		rt.touched.len = 0;
		for( int i = 0; i < touched.len; ++i ) evict( ids_at( &touched )[ i ] );
		rt.spare = touched;

		wire_ids orphans = rt.orphans;
		rt.orphans = rt.spare;
		rt.orphans.len = 0;
		for( int i = 0; i < orphans.len; ++i ) {
			wire_node* node = get( ids_at( &orphans )[ i ] );
			if( node && !node->has_owner && !node->root ) destroy( ids_at( &orphans )[ i ] );
		}
		rt.spare = orphans;
	}
}

static bool owning( const wire_type* type, wire_val value, wire_id* kid ) {
	if( type->kind == WIRE_OBJECT && value.obj ) {
		*kid = value.obj->node;
		return true;
	}
	if( type->kind == WIRE_MAYBE && type->item->kind == WIRE_OBJECT && value.box ) {
		*kid = ( ( wire_some* ) value.box )->value.obj->node;
		return true;
	}
	return false;
}

void wire_wait( void ) {
	if( !rt.frame ) wire_panic( "wait outside of task" );
	WIRE_LONGJMP( rt.frame->jump, 1 );
}

void wire_wait_on( wire_waiters* waiters ) {
	if( waiters->len == waiters->cap ) {
		waiters->cap = waiters->cap * 2 + 8;
		waiters->items = wire_grow( waiters->items, sizeof( wire_id ) * waiters->cap );
	}
	waiters->items[ waiters->len++ ] = rt.current;
	wire_wait();
}

void wire_wake_all( wire_waiters* waiters ) {
	wire_waiters all = *waiters;
	*waiters = ( wire_waiters ){ 0 };
	for( int i = 0; i < all.len; ++i ) mark( all.items[ i ] );
	wire_mem_free( all.items );
}

void wire_stale( wire_obj* obj, const wire_member* member, const wire_val* keys ) {
	wire_map* map = &obj->maps[ member->slot ];
	if( !keys ) {
		for( int i = 0; i < map->len; ++i ) mark( map->items[ i ].atom );
		return;
	}
	int found = map_find( map, member, keys );
	if( found >= 0 ) mark( map->items[ found ].atom );
}

static void say_failed( const char* where, wire_val reason ) {
	wire_text* text = ( wire_text* ) reason.box;
	say( 2, "failed at " );
	say( 2, where );
	say( 2, ": " );
	wire_out( 2, text->bytes, ( size_t ) text->len );
	say( 2, "\n" );
}

static _Noreturn void fault_raise( void ) {
	if( !rt.frame ) {
		say_failed( rt.fault_where, rt.fault );
		wire_halt( 1 );
	}
	WIRE_LONGJMP( rt.frame->jump, 2 );
}

_Noreturn void wire_fail( wire_val reason, const char* where ) {
	wire_retain( &wire_text_type, reason );
	rt.fault = reason;
	rt.fault_where = where;
	fault_raise();
}

static uint64_t effect_now( void );

static wire_val fault_take( void ) {
	wire_val reason = rt.fault;
	rt.fault = ( wire_val ){ .box = NULL };
	return reason;
}

void wire_trap_begin( wire_trap* trap ) {
	trap->scope = scope.len;
	trap->path = effect_now();
	trap->owned = wire_owned;
	trap->frame.prev = rt.frame;
	rt.frame = &trap->frame;
}

void wire_trap_end( wire_trap* trap ) {
	rt.frame = trap->frame.prev;
}

wire_val wire_trap_catch( wire_trap* trap, const wire_type* type ) {
	rt.frame = trap->frame.prev;
	wire_owned = trap->owned;
	scope_end( trap->scope );
	wire_back( trap->path );
	if( !rt.fault.box ) wire_wait();
	wire_val reason = fault_take();
	wire_val out = wire_some_new( type, reason );
	wire_release( &wire_text_type, reason );
	return out;
}

static void calc( wire_id id, const wire_val* next ) {
	wire_node* node = node_of( id );
	wire_obj* obj = node->obj;
	const wire_member* member = node->member;
	const wire_val* keys = node->keys;
	bool put = next != NULL;

	unlink_pubs( id );
	node_of( id )->busy = true;

	wire_id current = rt.current;
	rt.current = put ? none : id;

	int mark_scope = scope.len;
	wire_box* owned = wire_owned;
	wire_owned = NULL;
	wire_frame frame;
	frame.prev = rt.frame;
	rt.frame = &frame;

	if( WIRE_SETJMP( frame.jump ) ) {
		rt.frame = frame.prev;
		rt.current = current;
		wire_owned = owned;
		scope_end( mark_scope );
		node = node_of( id );
		node->busy = false;
		node->state = FRESH;
		if( !rt.fault.box ) {
			node->waiting = true;
			return;
		}
		node->waiting = false;
		wire_val reason = fault_take();
		wire_fault* old = node->failed ? fault_of( id.idx ) : NULL;
		bool changed = !old || !wire_eq( &wire_text_type, old->error, reason );
		if( node->has_value ) wire_release( member->type, node->value );
		node->has_value = false;
		node->failed = true;
		if( old ) {
			wire_release( &wire_text_type, old->error );
			old->error = reason;
			old->where = rt.fault_where;
		} else fault_put( id.idx, reason, rt.fault_where );
		release_kids( id, NULL );
		if( changed ) {
			node = node_of( id );
			for( int i = 0; i < node->subs.len; ++i ) mark_node( slot_of( links_at( &node->subs )[ i ].idx ) );
		}
		if( !put ) touch( id );
		return;
	}

	wire_val out;
	member->calc( obj, keys, next, &out );

	rt.frame = frame.prev;
	rt.current = current;
	wire_owned = owned;

	wire_id kid;
	bool has_kid = owning( member->type, out, &kid );
	if( has_kid ) adopt( id, kid );
	release_kids( id, has_kid ? &kid : NULL );

	node = node_of( id );
	node->busy = false;
	node->state = FRESH;
	node->waiting = false;
	if( node->failed ) {
		fault_drop( id.idx );
		node->failed = false;
	}

	bool changed = !node->has_value || !wire_eq( member->type, node->value, out );

	if( changed ) {
		wire_retain( member->type, out );
		if( node->has_value ) wire_release( member->type, node->value );
		node->value = out;
		node->has_value = true;
	}

	scope_end( mark_scope );

	if( changed ) {
		node = node_of( id );
		for( int i = 0; i < node->subs.len; ++i ) mark_node( slot_of( links_at( &node->subs )[ i ].idx ) );
	}

	if( !put && !node_of( id )->subs.len ) touch( id );
}

static void refresh( wire_id id ) {
	wire_node* node = get( id );
	if( !node ) return;
	if( node->busy ) wire_fail( wire_text_lit( "Cyclic dependency", 17 ), node->member ? node->member->name : "?" );

	if( node->state == DOUBT ) {
		for( int i = 0; i < node->pubs.len; ++i ) {
			wire_id pub = link_id( links_at( &node->pubs )[ i ] );
			refresh( pub );
			wire_node* dep = get( pub );
			node = get( id );
			if( !node ) return;
			if( dep && dep->waiting ) node->state = STALE;
			if( node->state != DOUBT ) break;
		}
		if( node->state == DOUBT ) node->state = FRESH;
	}

	if( node->state == STALE ) calc( id, NULL );
}

static size_t obj_size( const wire_class* cls ) {
	return sizeof( wire_obj ) + sizeof( wire_id ) * cls->atoms + sizeof( wire_map ) * cls->maps + sizeof( wire_bind ) * cls->binds;
}

wire_obj* wire_obj_new( const wire_class* cls, bool root ) {
	wire_obj* obj = box_alloc( obj_size( cls ) );
	obj->cls = cls;
	obj->atoms = ( wire_id* ) ( obj + 1 );
	obj->maps = ( wire_map* ) ( obj->atoms + cls->atoms );
	obj->binds = ( wire_bind* ) ( obj->maps + cls->maps );
	for( int i = 0; i < cls->atoms; ++i ) obj->atoms[ i ] = none;
	obj->node = alloc( NODE_OBJ, NULL, root );
	node_of( obj->node )->obj = obj;
	return obj;
}

void wire_obj_capture( wire_obj* obj, wire_obj* owner, int len, const wire_type* const* types, const wire_val* values ) {
	obj->bind_owner = owner;
	obj->captured_len = len;
	obj->captured_types = types;
	obj->captured = wire_pool_alloc( sizeof( wire_val ) * ( len + 1 ) );
	for( int i = 0; i < len; ++i ) {
		obj->captured[ i ] = values[ i ];
		wire_retain( types[ i ], values[ i ] );
	}
}

void wire_obj_destroy( wire_obj* obj ) {
	destroy( obj->node );
}

static bool keys_eq( const wire_member* member, const wire_val* left, const wire_val* right ) {
	if( key_scalar( member ) ) return member->key_types[ 0 ]->kind == WIRE_INT ? left[ 0 ].i == right[ 0 ].i : left[ 0 ].obj == right[ 0 ].obj;
	for( int i = 0; i < member->keys; ++i ) {
		if( !wire_eq( member->key_types[ i ], left[ i ], right[ i ] ) ) return false;
	}
	return true;
}

wire_val wire_read( wire_obj* obj, const wire_member* member, const wire_val* keys, const wire_val* next ) {
	if( obj->dead ) wire_panic( "access to destroyed object" );

	if( member->pure && !next ) {
		wire_val out;
		wire_box* owned = wire_owned;
		wire_owned = NULL;
		member->calc( obj, keys, NULL, &out );
		wire_owned = owned;
		wire_retain( member->type, out );
		return wire_keep( member->type, out );
	}

	wire_id id = none;
	wire_node* node = NULL;
	wire_id owner = obj->node;

	if( member->keys ) {
		wire_map* map = &obj->maps[ member->slot ];
		int found = map_find( map, member, keys );
		if( found >= 0 ) {
			id = map->items[ found ].atom;
			node = get( id );
		}
		if( !node ) {
			id = alloc( NODE_ATOM, &owner, false );
			node = slot_of( id.idx );
			wire_val* copy = member->keys == 1 ? &node->key : wire_grow( NULL, sizeof( wire_val ) * member->keys );
			for( int i = 0; i < member->keys; ++i ) {
				copy[ i ] = keys[ i ];
				wire_retain( member->key_types[ i ], copy[ i ] );
			}
			node->obj = obj;
			node->member = member;
			node->keys = copy;
			node->map = member->slot;
			node->solid = member->solid;
			if( found >= 0 ) map->items[ found ] = ( wire_entry ){ copy, id };
			else map_add( map, member, ( wire_entry ){ copy, id } );
		}
	} else {
		id = obj->atoms[ member->slot ];
		node = get( id );
		if( !node ) {
			id = alloc( NODE_ATOM, &owner, false );
			obj->atoms[ member->slot ] = id;
			node = slot_of( id.idx );
			node->obj = obj;
			node->member = member;
			node->solid = member->solid;
		}
	}

	if( next ) {
		calc( id, next );
		node = node_of( id );
	} else {
		track( id, node );
		if( node->state != FRESH || node->busy ) {
			refresh( id );
			node = node_of( id );
		}
	}
	if( node->waiting ) wire_wait();
	if( node->failed ) {
		wire_fault* fault = fault_of( id.idx );
		wire_fail( fault->error, fault->where );
	}

	wire_retain( member->type, node->value );
	return wire_keep( member->type, node->value );
}

void wire_sync( void ) {
	reap();
	for( int i = 0; i < rt.garbage_len; ++i ) box_free( rt.garbage[ i ], obj_size( rt.garbage[ i ]->cls ) );
	rt.garbage_len = 0;
}

int64_t wire_alive( void ) {
	int64_t count = 0;
	for( uint32_t i = 0; i < rt.len; ++i ) if( slot_of( i )->alive ) count += 1;
	return count;
}

typedef struct {
	uint64_t path;
	uint32_t place;
	uint32_t rep;
	bool text;
	int64_t result;
} wire_done;

typedef struct {
	uint64_t path;
	uint32_t place;
	uint32_t count;
	uint32_t gen;
} wire_rep;

static struct {
	wire_done* done;
	int len;
	int cap;
	int prior;
	int* table;
	int table_cap;
	uint32_t mask;
	wire_rep* reps;
	uint32_t reps_cap;
	uint32_t reps_len;
	uint32_t gen;
	uint64_t path;
	int slot;
	wire_done* spare;
	int spare_cap;
} effects = { .gen = 1 };

static uint32_t effect_hash( uint64_t path, uint32_t place, uint32_t rep ) {
	uint64_t h = ( path ^ ( ( uint64_t ) place << 32 | rep ) ) * 0x9E3779B97F4A7C15ull;
	return ( uint32_t )( h >> 32 ) ^ ( uint32_t ) h;
}

static uint64_t effect_path( uint64_t path, uint32_t place, uint32_t rep ) {
	uint64_t x = path * 0x9E3779B97F4A7C15ull ^ ( ( uint64_t ) place << 32 | rep );
	x ^= x >> 31;
	x *= 0xBF58476D1CE4E5B9ull;
	x ^= x >> 29;
	return x | 1;
}

static void reps_put( wire_rep* reps, uint32_t mask, wire_rep item ) {
	uint32_t h = effect_hash( item.path, item.place, 0 ) & mask;
	while( reps[ h ].gen == item.gen ) h = ( h + 1 ) & mask;
	reps[ h ] = item;
}

static uint32_t effect_rep( uint32_t place ) {
	if( ( effects.reps_len + 1 ) * 2 > effects.reps_cap ) {
		uint32_t cap = effects.reps_cap ? effects.reps_cap * 2 : 16;
		wire_rep* reps = wire_grow( NULL, sizeof( wire_rep ) * cap );
		memset( reps, 0, sizeof( wire_rep ) * cap );
		for( uint32_t i = 0; i < effects.reps_cap; ++i ) {
			if( effects.reps[ i ].gen == effects.gen ) reps_put( reps, cap - 1, effects.reps[ i ] );
		}
		wire_mem_free( effects.reps );
		effects.reps = reps;
		effects.reps_cap = cap;
	}

	uint32_t mask = effects.reps_cap - 1;
	uint32_t h = effect_hash( effects.path, place, 0 ) & mask;
	for( ; effects.reps[ h ].gen == effects.gen; h = ( h + 1 ) & mask ) {
		wire_rep* item = &effects.reps[ h ];
		if( item->path == effects.path && item->place == place ) return item->count++;
	}
	effects.reps[ h ] = ( wire_rep ){ effects.path, place, 1, effects.gen };
	effects.reps_len += 1;
	return 0;
}

static void effects_begin( void ) {
	effects.path = 0;
	effects.reps_len = 0;
	if( ++effects.gen == 0 ) {
		if( effects.reps_cap ) memset( effects.reps, 0, sizeof( wire_rep ) * effects.reps_cap );
		effects.gen = 1;
	}
	if( !effects.prior ) return;

	int cap = 8;
	while( cap < effects.prior * 2 ) cap *= 2;
	if( cap > effects.table_cap ) {
		effects.table = wire_grow( effects.table, sizeof( int ) * cap );
		effects.table_cap = cap;
	}
	effects.mask = cap - 1;
	memset( effects.table, 0, sizeof( int ) * cap );

	for( int i = 0; i < effects.prior; ++i ) {
		wire_done* item = &effects.done[ i ];
		uint32_t h = effect_hash( item->path, item->place, item->rep ) & effects.mask;
		while( effects.table[ h ] ) h = ( h + 1 ) & effects.mask;
		effects.table[ h ] = i + 1;
	}
}

uint64_t wire_call( uint32_t place ) {
	uint64_t path = effects.path;
	effects.path = effect_path( path, place, effect_rep( place ) );
	return path;
}

void wire_back( uint64_t path ) {
	effects.path = path;
}

static uint64_t effect_now( void ) {
	return effects.path;
}

bool wire_effect( uint32_t place ) {
	uint64_t path = effects.path;
	uint32_t rep = effect_rep( place );

	if( effects.prior ) {
		for( uint32_t h = effect_hash( path, place, rep ) & effects.mask; effects.table[ h ]; h = ( h + 1 ) & effects.mask ) {
			wire_done* item = &effects.done[ effects.table[ h ] - 1 ];
			if( item->path != path || item->place != place || item->rep != rep ) continue;
			effects.slot = effects.table[ h ] - 1;
			return false;
		}
	}

	if( effects.len == effects.cap ) {
		effects.cap = effects.cap * 2 + 8;
		effects.done = wire_grow( effects.done, sizeof( wire_done ) * effects.cap );
	}
	effects.slot = effects.len;
	effects.done[ effects.len++ ] = ( wire_done ){ path, place, rep, false, 0 };
	return true;
}

void wire_result_set( int64_t value ) {
	effects.done[ effects.slot ].result = value;
}

int64_t wire_result_get( void ) {
	return effects.done[ effects.slot ].result;
}

void wire_result_text_set( wire_val text ) {
	wire_retain( &wire_text_type, text );
	effects.done[ effects.slot ].text = true;
	effects.done[ effects.slot ].result = ( int64_t ) ( intptr_t ) text.box;
}

wire_val wire_result_text_get( void ) {
	wire_val text = { .box = ( wire_box* ) ( intptr_t ) effects.done[ effects.slot ].result };
	wire_retain( &wire_text_type, text );
	return wire_keep( &wire_text_type, text );
}

static void effects_drop( void ) {
	for( int i = 0; i < effects.len; ++i ) {
		if( effects.done[ i ].text ) wire_release( &wire_text_type, ( wire_val ){ .box = ( wire_box* ) ( intptr_t ) effects.done[ i ].result } );
	}
	if( effects.spare ) wire_mem_free( effects.done );
	else {
		effects.spare = effects.done;
		effects.spare_cap = effects.cap;
	}
	effects.done = NULL;
	effects.len = 0;
	effects.cap = 0;
	effects.prior = 0;
}

static int64_t exit_code = 0;

bool wire_exit( int64_t code ) {
	exit_code = code;
	return true;
}

void wire_assert( bool ok, const char* where ) {
	if( ok ) return;
	wire_failures += 1;
	say( 2, "assert failed at " );
	say( 2, where );
	say( 2, "\n" );
}

void wire_print( wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	wire_out( 1, own->bytes, ( size_t ) own->len );
	wire_out( 1, "\n", 1 );
}

void wire_warn( wire_val text ) {
	wire_text* own = ( wire_text* ) text.box;
	wire_out( 2, own->bytes, ( size_t ) own->len );
	wire_out( 2, "\n", 1 );
}

typedef struct {
	wire_obj* obj;
	wire_id node;
	wire_action action;
	wire_done* done;
	int len;
	int cap;
	wire_id sub;
} wire_task;

typedef struct {
	wire_task* items;
	int head;
	int len;
	int cap;
} wire_tasks;

static wire_tasks tasks;
static wire_tasks suspended;

static void tasks_push( wire_tasks* queue, wire_task task ) {
	if( queue->head + queue->len == queue->cap ) {
		if( queue->head ) {
			memmove( queue->items, queue->items + queue->head, sizeof( wire_task ) * queue->len );
			queue->head = 0;
		} else {
			queue->cap = queue->cap * 2 + 8;
			queue->items = wire_grow( queue->items, sizeof( wire_task ) * queue->cap );
		}
	}
	queue->items[ queue->head + queue->len++ ] = task;
}

static wire_task tasks_pop( wire_tasks* queue ) {
	wire_task task = queue->items[ queue->head++ ];
	queue->len -= 1;
	if( !queue->len ) queue->head = 0;
	return task;
}

void wire_after( wire_obj* obj, wire_action action ) {
	tasks_push( &tasks, ( wire_task ){ obj, obj->node, action, NULL, 0, 0, { UINT32_MAX, 0 } } );
}

static bool attempt( wire_task* task ) {
	if( !get( task->node ) ) wire_panic( "task on destroyed object" );

	effects.done = task->done;
	effects.len = task->len;
	effects.cap = task->cap;
	if( !effects.done && effects.spare ) {
		effects.done = effects.spare;
		effects.cap = effects.spare_cap;
		effects.spare = NULL;
	}
	effects.prior = task->len;
	effects_begin();

	if( !get( task->sub ) ) task->sub = alloc( NODE_TASK, NULL, true );

	int mark_scope = scope.len;
	wire_id current = rt.current;
	rt.current = task->sub;

	wire_frame frame;
	frame.prev = rt.frame;
	rt.frame = &frame;

	if( WIRE_SETJMP( frame.jump ) ) {
		rt.frame = frame.prev;
		rt.current = current;
		wire_owned = NULL;
		scope_end( mark_scope );
		if( !rt.fault.box ) {
			task->done = effects.done;
			task->len = effects.len;
			task->cap = effects.cap;
			return false;
		}
		wire_val reason = fault_take();
		wire_failures += 1;
		say_failed( rt.fault_where, reason );
		wire_release( &wire_text_type, reason );
		effects_drop();
		destroy( task->sub );
		return true;
	}

	task->action( task->obj, NULL );

	effects_drop();

	rt.frame = frame.prev;
	rt.current = current;
	scope_end( mark_scope );
	destroy( task->sub );
	return true;
}

static bool run_loop( bool yield ) {
	while( true ) {

		if( tasks.len ) {
			wire_task task = tasks_pop( &tasks );
			if( !attempt( &task ) ) tasks_push( &suspended, task );
			wire_sync();
			continue;
		}

		if( suspended.len ) {
			int got = wire_platform_pump();
			if( got == WIRE_PUMP_YIELD && yield ) return false;
			if( got < 0 ) wire_panic( "tasks wait forever" );
			if( got ) while( suspended.len ) tasks_push( &tasks, tasks_pop( &suspended ) );
			continue;
		}

		return true;
	}
}

static void run_end( wire_obj* root ) {
	wire_obj_destroy( root );
	wire_platform_done();
	wire_sync();
}

static void run( wire_obj* root, wire_action action ) {
	tasks_push( &tasks, ( wire_task ){ root, root->node, action, NULL, 0, 0, { UINT32_MAX, 0 } } );
	run_loop( false );
	run_end( root );
}

static wire_obj* main_root = NULL;

static int main_end( void ) {
	run_end( main_root );
	main_root = NULL;

	int64_t leaked_values = wire_live - wire_platform_values();
	int64_t leaked_nodes = wire_alive() - wire_platform_nodes();

	if( leaked_values || leaked_nodes ) {
		say( 2, "leaked " );
		say_int( 2, leaked_values );
		say( 2, " values, " );
		say_int( 2, leaked_nodes );
		say( 2, " nodes\n" );
		return 1;
	}

	return wire_failures ? 1 : ( int ) exit_code;
}

int wire_resume( void ) {
	if( !main_root ) return -1;
	if( !run_loop( true ) ) return -1;
	return main_end();
}

int wire_main( const wire_class* cls, wire_action action, int argc, char** argv ) {
	wire_platform_start( argc, argv );
	main_root = wire_obj_new( cls, true );
	tasks_push( &tasks, ( wire_task ){ main_root, main_root->node, action, NULL, 0, 0, { UINT32_MAX, 0 } } );
	return wire_resume();
}

int wire_test( const char* name, const wire_class* cls, wire_action action ) {
	wire_platform_test();

	int failures = wire_failures;
	int64_t live = wire_live;
	int64_t nodes = wire_alive();

	run( wire_obj_new( cls, true ), action );

	int64_t leaked_values = wire_live - live;
	int64_t leaked_nodes = wire_alive() - nodes;

	if( failures == wire_failures && !leaked_values && !leaked_nodes ) {
		say( 1, "ok " );
		say( 1, name );
		say( 1, "\n" );
		return 0;
	}

	say( 1, "fail " );
	say( 1, name );
	if( leaked_values || leaked_nodes ) {
		say( 1, " leaked " );
		say_int( 1, leaked_values );
		say( 1, " values, " );
		say_int( 1, leaked_nodes );
		say( 1, " nodes" );
	}
	say( 1, "\n" );
	return 1;
}
