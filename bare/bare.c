#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int64_t wire_bare_mix( int64_t seed, int64_t step ) {
	return seed * 31 + step;
}

int64_t wire_bare_tick( void ) {
	return 1;
}

#if !__STDC_HOSTED__

int wire_start( void );

#ifdef __wasm__

__attribute__(( import_module( "env" ), import_name( "write" ) )) void wire_bare_host( int stream, const char* bytes, size_t len );

void wire_platform_write( int stream, const char* bytes, size_t len ) {
	wire_bare_host( stream, bytes, len );
}

#elif defined( __arm__ )

static int semihost( int call, const void* arg ) {
	register int r0 __asm__( "r0" ) = call;
	register const void* r1 __asm__( "r1" ) = arg;
	__asm__ volatile( "bkpt 0xAB" : "+r"( r0 ) : "r"( r1 ) : "memory" );
	return r0;
}

void wire_platform_write( int stream, const char* bytes, size_t len ) {
	const void* args[ 3 ] = { ( const void* ) ( intptr_t ) stream, bytes, ( const void* ) len };
	semihost( 0x05, args );
}

_Noreturn void wire_platform_halt( int code ) {
	semihost( 0x18, code ? ( const void* ) 0x20023 : ( const void* ) 0x20026 );
	while( true ) {}
}

_Noreturn void _start( void ) {
	wire_platform_halt( wire_start() );
}

#endif

#endif
