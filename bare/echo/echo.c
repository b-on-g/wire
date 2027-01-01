#include <stddef.h>

#ifdef __wasm__

__attribute__(( import_module( "env" ), import_name( "write" ) )) void wire_bare_echo_host( int stream, const char* bytes, size_t len );

void wire_platform_write( int stream, const char* bytes, size_t len ) {
	wire_bare_echo_host( stream, bytes, len );
}

#endif
