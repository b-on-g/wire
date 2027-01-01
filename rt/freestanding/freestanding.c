#include "platform.h"

#ifndef WIRE_ARENA
#ifdef __wasm__
#define WIRE_ARENA ( 1 << 20 )
#else
#define WIRE_ARENA ( 1 << 14 )
#endif
#endif

void wire_platform_write( int stream, const char* bytes, size_t len );

__attribute__(( weak )) _Noreturn void wire_platform_halt( int code ) {
	( void ) code;
	while( true ) __builtin_trap();
}

__attribute__(( weak, aligned( 16 ) )) char wire_arena[ WIRE_ARENA ];
__attribute__(( weak )) const size_t wire_arena_size = WIRE_ARENA;

enum { ALIGN = sizeof( void* ) == 8 ? 16 : 8, SMALL = 512 };

typedef struct wire_block {
	size_t size;
	struct wire_block* next;
} wire_block;

static struct {
	size_t top;
	size_t live;
	wire_block* small[ SMALL / ALIGN + 1 ];
	wire_block* large;
} arena;

static wire_block* block_of( void* data ) {
	return ( wire_block* ) ( ( char* ) data - ALIGN );
}

#ifdef __wasm__
__attribute__(( export_name( "wire_arena_peak" ) ))
#endif
size_t wire_arena_peak( void ) {
	return arena.top;
}

#ifdef __wasm__
__attribute__(( export_name( "wire_arena_live" ) ))
#endif
size_t wire_arena_live( void ) {
	return arena.live;
}

void* wire_mem_alloc( size_t size ) {
	size = size ? ( size + ALIGN - 1 ) / ALIGN * ALIGN : ALIGN;
	wire_block* block = NULL;

	if( size <= SMALL ) {
		block = arena.small[ size / ALIGN ];
		if( block ) arena.small[ size / ALIGN ] = block->next;
	} else {
		for( wire_block** at = &arena.large; *at; at = &( *at )->next ) {
			if( ( *at )->size < size ) continue;
			block = *at;
			*at = block->next;
			break;
		}
	}

	if( !block ) {
		if( wire_arena_size - arena.top < size + ALIGN ) return NULL;
		block = ( wire_block* ) ( wire_arena + arena.top );
		block->size = size;
		arena.top += size + ALIGN;
	}

	arena.live += block->size + ALIGN;
	return ( char* ) block + ALIGN;
}

void wire_mem_free( void* data ) {
	if( !data ) return;
	wire_block* block = block_of( data );
	arena.live -= block->size + ALIGN;
	wire_block** list = block->size <= SMALL ? &arena.small[ block->size / ALIGN ] : &arena.large;
	block->next = *list;
	*list = block;
}

void* wire_mem_grow( void* data, size_t size ) {
	if( !data ) return wire_mem_alloc( size );
	size_t old = block_of( data )->size;
	if( size <= old ) return data;
	void* next = wire_mem_alloc( size );
	if( !next ) return NULL;
	__builtin_memcpy( next, data, old );
	wire_mem_free( data );
	return next;
}

void wire_out( int stream, const char* bytes, size_t len ) {
	wire_platform_write( stream, bytes, len );
}

_Noreturn void wire_halt( int code ) {
	wire_platform_halt( code );
}

static int copy( char* chunk, int len, const char* text ) {
	while( *text ) chunk[ len++ ] = *text++;
	return len;
}

int wire_float_format( char* chunk, int cap, double value ) {
	( void ) cap;
	int len = 0;

	if( value != value ) return copy( chunk, len, "nan" );
	if( value < 0 || ( value == 0 && 1 / value < 0 ) ) {
		chunk[ len++ ] = '-';
		value = -value;
	}
	if( value > 1.7976931348623157e308 ) return copy( chunk, len, "inf" );
	if( value == 0 ) return copy( chunk, len, "0" );

	int exp = 0;
	while( value >= 1e16 ) value /= 1e16, exp += 16;
	while( value >= 10 ) value /= 10, exp += 1;
	while( value < 1e-16 ) value *= 1e16, exp -= 16;
	while( value < 1 ) value *= 10, exp -= 1;

	uint64_t digits = ( uint64_t ) ( value * 100000 + 0.5 );
	if( digits >= 1000000 ) {
		digits /= 10;
		exp += 1;
	}

	char six[ 6 ];
	for( int i = 5; i >= 0; --i ) {
		six[ i ] = ( char ) ( '0' + digits % 10 );
		digits /= 10;
	}
	int used = 6;
	while( used > 1 && six[ used - 1 ] == '0' ) used -= 1;

	if( exp < -4 || exp >= 6 ) {
		chunk[ len++ ] = six[ 0 ];
		if( used > 1 ) chunk[ len++ ] = '.';
		for( int i = 1; i < used; ++i ) chunk[ len++ ] = six[ i ];
		chunk[ len++ ] = 'e';
		chunk[ len++ ] = exp < 0 ? '-' : '+';
		int power = exp < 0 ? -exp : exp;
		if( power >= 100 ) chunk[ len++ ] = ( char ) ( '0' + power / 100 );
		chunk[ len++ ] = ( char ) ( '0' + power / 10 % 10 );
		chunk[ len++ ] = ( char ) ( '0' + power % 10 );
	} else if( exp >= 0 ) {
		for( int i = 0; i <= exp; ++i ) chunk[ len++ ] = six[ i ];
		if( used > exp + 1 ) chunk[ len++ ] = '.';
		for( int i = exp + 1; i < used; ++i ) chunk[ len++ ] = six[ i ];
	} else {
		len = copy( chunk, len, "0." );
		for( int i = 1; i < -exp; ++i ) chunk[ len++ ] = '0';
		for( int i = 0; i < used; ++i ) chunk[ len++ ] = six[ i ];
	}

	chunk[ len ] = 0;
	return len;
}

static bool word( const char* at, const char* text ) {
	for( ; *text; ++at, ++text ) if( ( *at | 0x20 ) != *text ) return false;
	return true;
}

static bool digit( char byte ) {
	return byte >= '0' && byte <= '9';
}

double wire_float_parse( const char* bytes, const char** end ) {
	const char* at = bytes;
	while( *at == ' ' || ( *at >= '\t' && *at <= '\r' ) ) at += 1;
	bool minus = *at == '-';
	if( *at == '-' || *at == '+' ) at += 1;

	if( word( at, "infinity" ) || word( at, "inf" ) || word( at, "nan" ) ) {
		double value = word( at, "nan" ) ? __builtin_nan( "" ) : __builtin_inf();
		*end = at + ( word( at, "infinity" ) ? 8 : 3 );
		return minus ? -value : value;
	}

	uint64_t mantissa = 0;
	int scale = 0;
	int count = 0;

	for( ; digit( *at ); ++at, ++count ) {
		if( mantissa < 100000000000000000ull ) mantissa = mantissa * 10 + ( uint64_t ) ( *at - '0' );
		else scale += 1;
	}
	if( *at == '.' ) {
		for( ++at; digit( *at ); ++at, ++count ) {
			if( mantissa >= 100000000000000000ull ) continue;
			mantissa = mantissa * 10 + ( uint64_t ) ( *at - '0' );
			scale -= 1;
		}
	}
	if( !count ) {
		*end = bytes;
		return 0;
	}

	if( *at == 'e' || *at == 'E' ) {
		const char* mark = at++;
		bool down = *at == '-';
		if( *at == '-' || *at == '+' ) at += 1;
		if( !digit( *at ) ) at = mark;
		int power = 0;
		for( ; digit( *at ); ++at ) if( power < 10000 ) power = power * 10 + ( *at - '0' );
		scale += down ? -power : power;
	}

	double value = ( double ) mantissa;
	double ten = 1;
	int steps = scale < 0 ? -scale : scale;
	for( ; steps >= 22; steps -= 22 ) value = scale < 0 ? value / 1e22 : value * 1e22;
	while( steps-- ) ten *= 10;
	value = scale < 0 ? value / ten : value * ten;

	*end = at;
	return minus ? -value : value;
}

double fmod( double x, double y ) {
	union { double f; uint64_t i; } ux = { x }, uy = { y };
	int ex = ux.i >> 52 & 0x7ff;
	int ey = uy.i >> 52 & 0x7ff;
	uint64_t sx = ux.i >> 63;
	uint64_t i;

	if( uy.i << 1 == 0 || y != y || ex == 0x7ff ) return ( x * y ) / ( x * y );
	if( ux.i << 1 <= uy.i << 1 ) return ux.i << 1 == uy.i << 1 ? 0 * x : x;

	if( !ex ) {
		for( i = ux.i << 12; i >> 63 == 0; ex--, i <<= 1 ) {}
		ux.i <<= -ex + 1;
	} else {
		ux.i &= -1ull >> 12;
		ux.i |= 1ull << 52;
	}
	if( !ey ) {
		for( i = uy.i << 12; i >> 63 == 0; ey--, i <<= 1 ) {}
		uy.i <<= -ey + 1;
	} else {
		uy.i &= -1ull >> 12;
		uy.i |= 1ull << 52;
	}

	for( ; ex > ey; ex-- ) {
		i = ux.i - uy.i;
		if( i >> 63 == 0 ) {
			if( i == 0 ) return 0 * x;
			ux.i = i;
		}
		ux.i <<= 1;
	}
	i = ux.i - uy.i;
	if( i >> 63 == 0 ) {
		if( i == 0 ) return 0 * x;
		ux.i = i;
	}
	for( ; ux.i >> 52 == 0; ux.i <<= 1, ex-- ) {}

	if( ex > 0 ) {
		ux.i -= 1ull << 52;
		ux.i |= ( uint64_t ) ex << 52;
	} else {
		ux.i >>= -ex + 1;
	}
	ux.i |= sx << 63;
	return ux.f;
}

__attribute__(( no_builtin )) int memcmp( const void* left, const void* right, size_t len ) {
	const unsigned char* a = left;
	const unsigned char* b = right;
	for( size_t i = 0; i < len; ++i ) if( a[ i ] != b[ i ] ) return a[ i ] < b[ i ] ? -1 : 1;
	return 0;
}

__attribute__(( no_builtin )) size_t strlen( const char* text ) {
	size_t len = 0;
	while( text[ len ] ) len += 1;
	return len;
}

#ifdef __ARM_EABI__

__attribute__(( no_builtin )) void __aeabi_memset( void* data, size_t len, int value ) {
	unsigned char* bytes = data;
	for( size_t i = 0; i < len; ++i ) bytes[ i ] = ( unsigned char ) value;
}

__attribute__(( no_builtin )) void __aeabi_memclr( void* data, size_t len ) {
	__aeabi_memset( data, len, 0 );
}

#endif

#ifdef __wasm__

typedef struct {
	void* call;
	uint32_t label;
	struct {
		void* env;
		int val;
	} arg;
} wire_sjlj;

void __wasm_setjmp( void* env, uint32_t label, void* call ) {
	wire_sjlj* jump = env;
	jump->call = call;
	jump->label = label;
}

uint32_t __wasm_setjmp_test( void* env, void* call ) {
	wire_sjlj* jump = env;
	return jump->call == call ? jump->label : 0;
}

void __wasm_longjmp( void* env, int val ) {
	wire_sjlj* jump = env;
	jump->arg.env = env;
	jump->arg.val = val ? val : 1;
	__builtin_wasm_throw( 1, &jump->arg );
}

__asm__( ".globl __c_longjmp\n.tagtype __c_longjmp i32\n__c_longjmp:\n" );

#endif

void wire_platform_start( int argc, char** argv ) {
	( void ) argc;
	( void ) argv;
}

void wire_platform_test( void ) {}

int wire_platform_pump( void ) {
	return -1;
}

void wire_platform_done( void ) {}

int64_t wire_platform_values( void ) {
	return 0;
}

int64_t wire_platform_nodes( void ) {
	return 0;
}

int main( int argc, char** argv );

#ifdef __wasm__
__attribute__(( export_name( "wire_start" ) ))
#endif
int wire_start( void ) {
	return main( 0, NULL );
}
