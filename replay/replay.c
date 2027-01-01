#include <stdint.h>

static char stamp[ 16 ] = "stamp 0";

const char* wire_replay_stamp( void ) {
	stamp[ 6 ] += 1;
	return stamp;
}
