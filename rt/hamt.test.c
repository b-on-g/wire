#include "hamt.h"

#include <stdio.h>
#include <stdlib.h>

static const wire_type int_type = { WIRE_INT, NULL, 0, NULL };
static const wire_type* const pair_types[] = { &int_type };
static const wire_type dict_type = { WIRE_DICT, &int_type, 1, pair_types };

static int failures = 0;

static void check( bool ok, const char* what ) {
	if( ok ) return;
	fprintf( stderr, "hamt: %s\n", what );
	++failures;
}

static uint64_t strong( int64_t key ) {
	uint64_t hash = ( uint64_t ) key * 0x9e3779b97f4a7c15ull;
	return hash ^ ( hash >> 29 );
}

static uint64_t weak( int64_t key ) {
	return ( uint64_t ) ( key % 7 ) * 0x1111111111111111ull;
}

static wire_val num( int64_t value ) {
	return ( wire_val ){ .i = value };
}

static wire_hamt* put( wire_hamt* map, uint64_t ( *hash )( int64_t ), int64_t key, int64_t value ) {
	wire_hamt_change change;
	wire_val old;
	wire_hamt* next = wire_hamt_set( &dict_type, map, hash( key ), num( key ), num( value ), &change, &old );
	wire_hamt_release( &dict_type, map );
	return next;
}

static wire_hamt* drop( wire_hamt* map, uint64_t ( *hash )( int64_t ), int64_t key ) {
	wire_hamt_change change;
	wire_val old;
	wire_hamt* next = wire_hamt_drop( &dict_type, map, hash( key ), num( key ), &change, &old );
	wire_hamt_release( &dict_type, map );
	return next;
}

static int64_t size( const wire_hamt* map ) {
	static wire_val pairs[ 2 * 4096 ];
	return wire_hamt_pairs( map, pairs );
}

static bool matches( const wire_hamt* map, uint64_t ( *hash )( int64_t ), const int64_t* model, int64_t keys ) {
	int64_t count = 0;
	for( int64_t key = 0; key < keys; ++key ) {
		const wire_val* found = wire_hamt_get( &dict_type, map, hash( key ), num( key ) );
		if( model[ key ] < 0 ? found != NULL : !found || found->i != model[ key ] ) return false;
		if( model[ key ] >= 0 ) ++count;
	}
	return size( map ) == count;
}

static void random_ops( uint64_t ( *hash )( int64_t ), const char* name ) {
	enum { keys = 500, steps = 20000 };
	static int64_t model[ keys ];
	for( int64_t i = 0; i < keys; ++i ) model[ i ] = -1;

	wire_hamt* map = NULL;
	srand( 7 );

	for( int step = 0; step < steps; ++step ) {
		int64_t key = rand() % keys;
		if( rand() % 3 ) {
			int64_t value = rand() % 4;
			map = put( map, hash, key, value );
			model[ key ] = value;
		} else {
			map = drop( map, hash, key );
			model[ key ] = -1;
		}
		if( step % 1000 == 0 ) check( matches( map, hash, model, keys ), name );
	}

	check( matches( map, hash, model, keys ), name );

	wire_hamt* again = NULL;
	for( int64_t key = keys - 1; key >= 0; --key ) {
		if( model[ key ] >= 0 ) again = put( again, hash, key, model[ key ] );
	}
	check( wire_hamt_eq( &dict_type, map, again ), "same pairs in other order are equal" );

	again = put( again, hash, 0, 9 );
	check( !wire_hamt_eq( &dict_type, map, again ), "different value is not equal" );

	for( int64_t key = 0; key < keys; ++key ) map = drop( map, hash, key );
	check( map == NULL, "dropping every key gives empty map" );

	wire_hamt_release( &dict_type, again );
}

static void persistence( void ) {
	wire_hamt* first = NULL;
	for( int64_t key = 0; key < 1000; ++key ) first = put( first, strong, key, key );

	wire_hamt_retain( first );
	wire_hamt* second = put( first, strong, 5, 50 );
	wire_hamt_retain( second );
	wire_hamt* third = drop( second, strong, 7 );

	check( wire_hamt_get( &dict_type, first, strong( 5 ), num( 5 ) )->i == 5, "old version keeps value" );
	check( wire_hamt_get( &dict_type, second, strong( 5 ), num( 5 ) )->i == 50, "new version has value" );
	check( wire_hamt_get( &dict_type, second, strong( 7 ), num( 7 ) ) != NULL, "old version keeps key" );
	check( wire_hamt_get( &dict_type, third, strong( 7 ), num( 7 ) ) == NULL, "new version lost key" );
	check( size( first ) == 1000 && size( second ) == 1000 && size( third ) == 999, "sizes of versions" );

	wire_hamt_release( &dict_type, first );
	wire_hamt_release( &dict_type, second );
	wire_hamt_release( &dict_type, third );
}

static void same_value_keeps_node( void ) {
	wire_hamt* map = put( NULL, strong, 1, 1 );
	wire_hamt_change change;
	wire_val old;

	wire_hamt* next = wire_hamt_set( &dict_type, map, strong( 1 ), num( 1 ), num( 1 ), &change, &old );
	check( next == map && change == WIRE_HAMT_SAME, "same value returns same map" );
	wire_hamt_release( &dict_type, next );

	next = wire_hamt_drop( &dict_type, map, strong( 2 ), num( 2 ), &change, &old );
	check( next == map && change == WIRE_HAMT_SAME, "missing key drop returns same map" );
	wire_hamt_release( &dict_type, next );

	next = wire_hamt_set( &dict_type, map, strong( 1 ), num( 1 ), num( 2 ), &change, &old );
	check( next != map && change == WIRE_HAMT_REPLACED && old.i == 1, "replace reports old value" );
	wire_hamt_release( &dict_type, next );

	wire_hamt_release( &dict_type, map );
}

static void shares_structure( void ) {
	wire_hamt* map = NULL;
	for( int64_t key = 0; key < 100000; ++key ) map = put( map, strong, key, key );

	int64_t before = wire_live;
	wire_hamt_change change;
	wire_val old;
	wire_hamt* next = wire_hamt_set( &dict_type, map, strong( 42 ), num( 42 ), num( 0 ), &change, &old );
	check( wire_live - before <= 14, "set copies only path to key" );
	wire_hamt* less = wire_hamt_drop( &dict_type, next, strong( 43 ), num( 43 ), &change, &old );
	check( wire_live - before <= 28, "drop copies only path to key" );

	wire_hamt_release( &dict_type, less );
	wire_hamt_release( &dict_type, next );
	wire_hamt_release( &dict_type, map );
}

int main( void ) {
	random_ops( strong, "strong hash matches model" );
	random_ops( weak, "colliding hash matches model" );
	persistence();
	same_value_keeps_node();
	shares_structure();
	check( wire_live == 0, "no nodes leaked" );

	if( failures ) return 1;
	printf( "hamt: ok\n" );
	return 0;
}
