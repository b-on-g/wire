#include <stdint.h>

#ifdef _WIN32

#include <windows.h>

#pragma comment( lib, "gdi32" )
#pragma comment( linker, "/subsystem:windows" )

int64_t wire_ffi_gui_depth( int64_t fallback ) {
	HDC screen = CreateCompatibleDC( NULL );
	if( !screen ) return fallback;
	int64_t bits = GetDeviceCaps( screen, BITSPIXEL );
	DeleteDC( screen );
	return bits;
}

#else

int64_t wire_ffi_gui_depth( int64_t fallback ) {
	return fallback;
}

#endif
