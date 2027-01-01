#include <stdbool.h>
#include <stdint.h>

int64_t wire_ffi_crc( const int64_t* bytes, int64_t len ) {
	uint32_t crc = 0xFFFFFFFFu;
	for( int64_t i = 0; i < len; ++i ) {
		crc ^= ( uint32_t ) bytes[ i ];
		for( int bit = 0; bit < 8; ++bit ) crc = crc >> 1 ^ ( 0xEDB88320u & -( crc & 1 ) );
	}
	return ( int64_t ) ( crc ^ 0xFFFFFFFFu );
}

double wire_ffi_scale( double value, double by ) {
	return value * by;
}

bool wire_ffi_even( int64_t value ) {
	return value % 2 == 0;
}

const char* wire_ffi_greet( const char* bytes, int64_t len ) {
	static char out[ 64 ];
	int64_t at = 0;
	for( const char* head = "hi, "; *head; ++head ) out[ at++ ] = *head;
	for( int64_t i = 0; i < len && at < 63; ++i ) out[ at++ ] = bytes[ i ];
	out[ at ] = 0;
	return out;
}

int64_t wire_ffi_size( const char* bytes, int64_t len ) {
	( void ) bytes;
	return len;
}

static int64_t counter = 0;

int64_t wire_ffi_count( int64_t step ) {
	counter += step;
	return counter;
}

void wire_ffi_reset( void ) {
	counter = 0;
}
