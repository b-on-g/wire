#pragma once

#include "rt.h"

#ifndef WIRE_POOL_CHUNK
#if __STDC_HOSTED__
#define WIRE_POOL_CHUNK ( 1 << 18 )
#else
#define WIRE_POOL_CHUNK ( 1 << 12 )
#endif
#endif

#ifndef WIRE_PAGE_BITS
#if __STDC_HOSTED__
#define WIRE_PAGE_BITS 10
#else
#define WIRE_PAGE_BITS 5
#endif
#endif

enum { WIRE_POOL_STEP = 16, WIRE_POOL_MAX = 512, WIRE_PUMP_YIELD = -2 };

typedef struct {
	void* free[ WIRE_POOL_MAX / WIRE_POOL_STEP + 1 ];
	char* chunk;
	size_t left;
} wire_slab;

typedef struct {
	wire_id* items;
	int len;
	int cap;
} wire_waiters;

extern const wire_type wire_text_type;
extern const wire_type wire_int_type;
extern const wire_type wire_maybe_text_type;
extern const wire_type wire_list_text_type;
extern const wire_type wire_maybe_list_text_type;

_Noreturn void wire_panic( const char* message );
void* wire_grow( void* data, size_t size );
void* wire_slab_alloc( wire_slab* slab, size_t size );
void wire_slab_free( wire_slab* slab, void* block, size_t size );
wire_val wire_text_raw( const char* bytes, int64_t len );
wire_val wire_text_temp( const char* bytes, int64_t len );
void wire_wait_on( wire_waiters* waiters );
void wire_wake_all( wire_waiters* waiters );
void wire_stale( wire_obj* obj, const wire_member* member, const wire_val* keys );

void* wire_mem_alloc( size_t size );
void* wire_mem_grow( void* data, size_t size );
void wire_mem_free( void* data );
void wire_out( int stream, const char* bytes, size_t len );
_Noreturn void wire_halt( int code );
int wire_float_format( char* chunk, int cap, double value );
double wire_float_parse( const char* bytes, const char** end );

void wire_platform_start( int argc, char** argv );
void wire_platform_test( void );
int wire_platform_pump( void );
int wire_resume( void );
void wire_platform_done( void );
int64_t wire_platform_values( void );
int64_t wire_platform_nodes( void );
