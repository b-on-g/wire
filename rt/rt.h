#pragma once

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if __STDC_HOSTED__
#include <setjmp.h>
typedef jmp_buf wire_jump;
#ifdef _WIN32
#define WIRE_SETJMP( buf ) setjmp( buf )
#define WIRE_LONGJMP( buf, val ) longjmp( buf, val )
#else
#define WIRE_SETJMP( buf ) _setjmp( buf )
#define WIRE_LONGJMP( buf, val ) _longjmp( buf, val )
#endif
#elif defined( __wasm__ )
typedef void* wire_jump[ 4 ];
int setjmp( void* buf );
_Noreturn void longjmp( void* buf, int val );
#define WIRE_SETJMP( buf ) setjmp( buf )
#define WIRE_LONGJMP( buf, val ) longjmp( buf, val )
#else
typedef void* wire_jump[ 5 ];
#define WIRE_SETJMP( buf ) __builtin_setjmp( buf )
#define WIRE_LONGJMP( buf, val ) __builtin_longjmp( buf, 1 )
#endif

typedef struct wire_frame {
	wire_jump jump;
	struct wire_frame* prev;
} wire_frame;

typedef enum {
	WIRE_VOID,
	WIRE_INT,
	WIRE_FLOAT,
	WIRE_BOOL,
	WIRE_TEXT,
	WIRE_LIST,
	WIRE_MAYBE,
	WIRE_RECORD,
	WIRE_OBJECT,
	WIRE_DICT,
} wire_kind;

typedef struct wire_type wire_type;

struct wire_type {
	wire_kind kind;
	const wire_type* item;
	int fields;
	const wire_type* const* field_types;
};

typedef struct wire_box {
	int32_t rc;
	uint32_t size;
	const wire_type* type;
} wire_box;

typedef struct wire_obj wire_obj;

typedef union wire_val {
	int64_t i;
	double f;
	bool b;
	wire_box* box;
	wire_obj* obj;
} wire_val;

typedef struct {
	wire_box head;
	int64_t len;
	uint64_t hash;
	int ascii;
	int64_t* marks;
	char bytes[];
} wire_text;

typedef struct wire_store wire_store;

typedef struct {
	wire_box head;
	int64_t len;
	wire_val* items;
	wire_store* store;
	uint64_t hash;
} wire_list;

typedef struct {
	wire_box head;
	uint64_t hash;
	wire_val fields[];
} wire_record;

typedef struct wire_hamt wire_hamt;

typedef struct {
	wire_box head;
	int64_t len;
	uint64_t sum;
	wire_hamt* root;
} wire_dict;

typedef struct {
	wire_box head;
	wire_val value;
} wire_some;

typedef struct {
	uint32_t idx;
	uint32_t gen;
} wire_id;

typedef void ( *wire_calc )( wire_obj* self, const wire_val* keys, const wire_val* next, wire_val* out );

typedef void ( *wire_bind )( wire_obj* child, wire_val* out );

typedef void ( *wire_action )( wire_obj* self, const wire_val* args );

typedef struct {
	const char* name;
	const wire_type* type;
	bool solid;
	int keys;
	const wire_type* const* key_types;
	wire_calc calc;
	int slot;
	bool pure;
} wire_member;

typedef struct {
	const char* name;
	int atoms;
	int maps;
	int binds;
} wire_class;

typedef struct {
	wire_val* keys;
	wire_id atom;
} wire_entry;

typedef struct {
	wire_entry* items;
	int len;
	int cap;
	int32_t* index;
	int index_cap;
	int index_used;
} wire_map;

struct wire_obj {
	const wire_class* cls;
	wire_id node;
	wire_id* atoms;
	wire_map* maps;
	wire_bind* binds;
	wire_obj* bind_owner;
	wire_val* captured;
	const wire_type* const* captured_types;
	int captured_len;
	bool dead;
};

typedef struct {
	char* data;
	int64_t len;
	int64_t cap;
} wire_buf;

typedef struct {
	const wire_type* type;
	int slot;
	int64_t cap;
} wire_list_builder;

extern int64_t wire_live;
extern int wire_failures;
extern wire_box* wire_owned;

void* wire_pool_alloc( size_t size );
void wire_pool_free( void* block, size_t size );

void wire_free( wire_box* box );
bool wire_eq( const wire_type* type, wire_val left, wire_val right );

wire_val wire_keep( const wire_type* type, wire_val value );
bool wire_effect( uint32_t place );
uint64_t wire_call( uint32_t place );
void wire_back( uint64_t path );
void wire_result_set( int64_t value );
int64_t wire_result_get( void );
void wire_result_text_set( wire_val text );
wire_val wire_result_text_get( void );
wire_val wire_file( wire_val path );
bool wire_write( wire_val path, wire_val text );
int64_t wire_exec( wire_val command, wire_val args );
wire_val wire_dir( wire_val path );
wire_val wire_arg( int64_t index );
bool wire_exit( int64_t code );
void wire_wait( void );

typedef struct {
	wire_frame frame;
	int scope;
	uint64_t path;
	wire_box* owned;
} wire_trap;

_Noreturn void wire_fail( wire_val reason, const char* where );
void wire_trap_begin( wire_trap* trap );
void wire_trap_end( wire_trap* trap );
wire_val wire_trap_catch( wire_trap* trap, const wire_type* type );
wire_val wire_stdin( int64_t index );
wire_val wire_request_method( int64_t index );
wire_val wire_request_path( int64_t index );
wire_val wire_request_body( int64_t index );
bool wire_serve( int64_t port );
bool wire_respond( int64_t index, int64_t status, wire_val body );

wire_val wire_text_lit( const char* bytes, int64_t len );
wire_val wire_text_c( const char* bytes );
wire_val wire_text_cat( wire_val left, wire_val right );
wire_val wire_text_cat_own( wire_val left, wire_val right, bool own );
int wire_text_cmp( wire_val left, wire_val right );
int64_t wire_text_size( wire_val text );
wire_val wire_text_trim( wire_val text );
wire_val wire_text_slice( wire_val text, int64_t from, int64_t to );
wire_val wire_text_find( const wire_type* type, wire_val text, wire_val part );
wire_val wire_text_split( const wire_type* type, wire_val text, wire_val separator );
wire_val wire_text_chars( const wire_type* type, wire_val text );
wire_val wire_text_bytes( const wire_type* type, wire_val text );
wire_val wire_text_int( const wire_type* type, wire_val text );
wire_val wire_text_float( const wire_type* type, wire_val text );

void wire_buf_lit( wire_buf* buf, const char* bytes, int64_t len );
void wire_buf_int( wire_buf* buf, int64_t value );
void wire_buf_float( wire_buf* buf, double value );
void wire_buf_bool( wire_buf* buf, bool value );
void wire_buf_text( wire_buf* buf, wire_val text );
wire_val wire_buf_done( wire_buf* buf );

wire_val wire_dict_new( const wire_type* type, const wire_val* pairs, int64_t count );
wire_val wire_dict_get( const wire_type* type, wire_val dict, wire_val key );
wire_val wire_dict_set( const wire_type* type, wire_val dict, wire_val key, wire_val value );
wire_val wire_dict_drop( const wire_type* type, wire_val dict, wire_val key );
wire_val wire_dict_set_own( const wire_type* type, wire_val dict, wire_val key, wire_val value, bool own );
wire_val wire_dict_drop_own( const wire_type* type, wire_val dict, wire_val key, bool own );
int64_t wire_dict_size( wire_val dict );
wire_val wire_dict_keys( const wire_type* type, wire_val dict );

wire_val wire_some_new( const wire_type* type, wire_val inner );

wire_val wire_record_new( const wire_type* type, const wire_val* fields );
wire_val wire_record_get( wire_val record, int index );

void wire_list_begin( wire_list_builder* builder, const wire_type* type );
void wire_list_begin_cap( wire_list_builder* builder, const wire_type* type, int64_t cap );
void wire_list_run( wire_list_builder* builder, wire_val list, int64_t from, int64_t to );
wire_val wire_list_same( const wire_type* type, wire_val list );
wire_val wire_list_at( const wire_type* type, wire_val list, int64_t at );
wire_val wire_list_upsert_at( const wire_type* type, wire_val list, int64_t at, wire_val value );
bool wire_list_alone( const wire_type* type, wire_val list, bool own );
wire_val wire_list_upsert_at_own( const wire_type* type, wire_val list, int64_t at, wire_val value, bool own );
void wire_list_cut( wire_val list, int64_t len );
void wire_list_add( wire_list_builder* builder, wire_val item );
void wire_list_add_all( wire_list_builder* builder, wire_val list );
wire_val wire_list_end( wire_list_builder* builder );

wire_val wire_list_map( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member );
wire_val wire_list_find( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member, wire_val key );
wire_val wire_list_upsert( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member, wire_val key, wire_val value );
wire_val wire_list_drop( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member, wire_val key );
wire_val wire_list_fold( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member, wire_val init );
int64_t wire_list_index( wire_val list, wire_obj* owner, const wire_member* member, wire_val key );
wire_val wire_list_sort( const wire_type* type, wire_val list, wire_obj* owner, const wire_member* member );
wire_val wire_list_get( const wire_type* type, wire_val list, int64_t index );
wire_val wire_list_item( wire_val list, int64_t index, const char* where );
wire_val wire_list_sum( wire_val list );
int64_t wire_list_size( wire_val list );
wire_val wire_list_join( wire_val list, wire_val separator );

#define WIRE_INLINE static inline __attribute__(( always_inline ))

#define WIRE_TEXT_C( value ) ( ( wire_text* ) ( value ).box )->bytes, ( ( wire_text* ) ( value ).box )->len
#define WIRE_INTS_C( value ) ( const int64_t* ) ( ( wire_list* ) ( value ).box )->items, ( ( wire_list* ) ( value ).box )->len

#define WIRE_BOXED ( 1u << WIRE_TEXT | 1u << WIRE_LIST | 1u << WIRE_MAYBE | 1u << WIRE_RECORD | 1u << WIRE_DICT )

WIRE_INLINE bool wire_boxed( const wire_type* type ) {
	return WIRE_BOXED >> type->kind & 1;
}

WIRE_INLINE void wire_retain( const wire_type* type, wire_val value ) {
	if( wire_boxed( type ) && value.box ) value.box->rc += 1;
}

WIRE_INLINE void wire_release( const wire_type* type, wire_val value ) {
	if( !wire_boxed( type ) || !value.box ) return;
	if( --value.box->rc > 0 ) return;
	wire_free( value.box );
}

WIRE_INLINE int64_t wire_scan( wire_val list, wire_obj* owner, wire_calc calc, wire_kind kind, wire_val key, int64_t from ) {
	wire_list* own = ( wire_list* ) list.box;
	int64_t len = own->len;
	for( int64_t i = from; i < len; ++i ) {
		wire_val out;
		calc( owner, &own->items[ i ], NULL, &out );
		if( kind == WIRE_BOOL ? out.b == key.b : out.i == key.i ) return i;
	}
	return -1;
}

WIRE_INLINE wire_val wire_list_find_pure( const wire_type* type, wire_val list, wire_obj* owner, wire_calc calc, wire_kind kind, wire_val key ) {
	return wire_list_at( type, list, wire_scan( list, owner, calc, kind, key, 0 ) );
}

WIRE_INLINE wire_val wire_list_upsert_pure( const wire_type* type, wire_val list, wire_obj* owner, wire_calc calc, wire_kind kind, wire_val key, wire_val value ) {
	return wire_list_upsert_at( type, list, wire_scan( list, owner, calc, kind, key, 0 ), value );
}

WIRE_INLINE wire_val wire_list_drop_pure( const wire_type* type, wire_val list, wire_obj* owner, wire_calc calc, wire_kind kind, wire_val key ) {
	int64_t at = wire_scan( list, owner, calc, kind, key, 0 );
	if( at < 0 ) return wire_list_same( type, list );
	int64_t len = ( ( wire_list* ) list.box )->len;
	wire_list_builder builder;
	wire_list_begin_cap( &builder, type, len );
	int64_t run = 0;
	while( at >= 0 ) {
		wire_list_run( &builder, list, run, at );
		run = at + 1;
		at = wire_scan( list, owner, calc, kind, key, run );
	}
	wire_list_run( &builder, list, run, len );
	return wire_list_end( &builder );
}

WIRE_INLINE wire_val wire_list_upsert_pure_own( const wire_type* type, wire_val list, wire_obj* owner, wire_calc calc, wire_kind kind, wire_val key, wire_val value, bool own ) {
	return wire_list_upsert_at_own( type, list, wire_scan( list, owner, calc, kind, key, 0 ), value, own );
}

WIRE_INLINE wire_val wire_list_drop_pure_own( const wire_type* type, wire_val list, wire_obj* owner, wire_calc calc, wire_kind kind, wire_val key, bool own ) {
	if( !wire_list_alone( type, list, own ) ) return wire_list_drop_pure( type, list, owner, calc, kind, key );
	wire_list* items = ( wire_list* ) list.box;
	int64_t len = items->len;
	int64_t kept = 0;
	for( int64_t i = 0; i < len; ++i ) {
		wire_val out;
		calc( owner, &items->items[ i ], NULL, &out );
		if( kind == WIRE_BOOL ? out.b == key.b : out.i == key.i ) continue;
		wire_val item = items->items[ i ];
		items->items[ i ] = items->items[ kept ];
		items->items[ kept++ ] = item;
	}
	for( int64_t i = kept; i < len; ++i ) wire_release( type->item, items->items[ i ] );
	wire_list_cut( list, kept );
	return list;
}

WIRE_INLINE bool wire_mine( wire_val value ) {
	return value.box && value.box == wire_owned;
}

wire_obj* wire_obj_new( const wire_class* cls, bool root );
void wire_obj_capture( wire_obj* obj, wire_obj* owner, int len, const wire_type* const* types, const wire_val* values );
void wire_obj_destroy( wire_obj* obj );

wire_val wire_read( wire_obj* obj, const wire_member* member, const wire_val* keys, const wire_val* next );

void wire_sync( void );
int64_t wire_alive( void );

void wire_assert( bool ok, const char* where );
void wire_print( wire_val text );
void wire_warn( wire_val text );
void wire_after( wire_obj* obj, wire_action action );
int wire_test( const char* name, const wire_class* cls, wire_action action );
int wire_main( const wire_class* cls, wire_action action, int argc, char** argv );
