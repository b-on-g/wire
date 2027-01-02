#include "hamt.h"

static const wire_hamt empty = { 0 };

static int32_t bits( uint32_t map ) {
	return __builtin_popcount( map );
}

static wire_hamt** kids_of( const wire_hamt* node ) {
	return ( wire_hamt** ) ( node->entries + node->count );
}

static bool collision( const wire_hamt* node ) {
	return node->data == 0 && node->count > 0;
}

static size_t size( int32_t count, int32_t nodes ) {
	return sizeof( wire_hamt ) + sizeof( wire_hamt_entry ) * count + sizeof( wire_hamt* ) * nodes;
}

static wire_hamt* alloc( int32_t count, int32_t nodes ) {
	wire_hamt* node = wire_pool_alloc( size( count, nodes ) );
	wire_live += 1;
	node->rc = 1;
	node->data = 0;
	node->kids = 0;
	node->count = count;
	node->nodes = nodes;
	return node;
}

static void entry_retain( const wire_type* type, const wire_hamt_entry* entry ) {
	wire_retain( type->field_types[ 0 ], entry->key );
	wire_retain( type->item, entry->value );
}

static void entry_release( const wire_type* type, const wire_hamt_entry* entry ) {
	wire_release( type->field_types[ 0 ], entry->key );
	wire_release( type->item, entry->value );
}

static void node_free( wire_hamt* node ) {
	wire_pool_free( node, size( node->count, node->nodes ) );
	wire_live -= 1;
}

void wire_hamt_retain( wire_hamt* node ) {
	if( node ) node->rc += 1;
}

void wire_hamt_release( const wire_type* type, wire_hamt* node ) {
	if( !node || --node->rc > 0 ) return;

	for( int32_t i = 0; i < node->count; ++i ) {
		entry_release( type, &node->entries[ i ] );
	}

	wire_hamt** kids = kids_of( node );
	for( int32_t i = 0; i < node->nodes; ++i ) wire_hamt_release( type, kids[ i ] );

	node_free( node );
}

static wire_hamt* reshape(
	const wire_type* type, const wire_hamt* node, uint32_t data, uint32_t kids,
	int32_t skip_entry, const wire_hamt_entry* put, int32_t put_at,
	int32_t skip_kid, wire_hamt* kid, int32_t kid_at, bool move
) {
	wire_hamt* out = alloc( node->count - ( skip_entry >= 0 ) + ( put != NULL ), node->nodes - ( skip_kid >= 0 ) + ( kid != NULL ) );
	out->data = data;
	out->kids = kids;

	int32_t at = 0;
	for( int32_t i = 0; i <= node->count; ++i ) {
		if( put && at == put_at ) {
			out->entries[ at++ ] = *put;
			entry_retain( type, put );
			put = NULL;
		}
		if( i == node->count ) break;
		if( i == skip_entry ) continue;
		out->entries[ at++ ] = node->entries[ i ];
		if( !move ) entry_retain( type, &node->entries[ i ] );
	}

	wire_hamt** from = kids_of( node );
	wire_hamt** into = kids_of( out );
	at = 0;
	for( int32_t i = 0; i <= node->nodes; ++i ) {
		if( kid && at == kid_at ) {
			into[ at++ ] = kid;
			kid = NULL;
		}
		if( i == node->nodes ) break;
		if( i == skip_kid ) continue;
		into[ at++ ] = from[ i ];
		if( !move ) from[ i ]->rc += 1;
	}

	if( move ) node_free( ( wire_hamt* ) node );
	return out;
}

static wire_hamt* rebuild(
	const wire_type* type, const wire_hamt* node, uint32_t data, uint32_t kids,
	int32_t skip_entry, const wire_hamt_entry* put, int32_t put_at,
	int32_t skip_kid, wire_hamt* kid, int32_t kid_at
) {
	return reshape( type, node, data, kids, skip_entry, put, put_at, skip_kid, kid, kid_at, false );
}

static wire_hamt* moved(
	const wire_type* type, wire_hamt* node, uint32_t data, uint32_t kids,
	int32_t skip_entry, const wire_hamt_entry* put, int32_t put_at,
	int32_t skip_kid, wire_hamt* kid, int32_t kid_at
) {
	return reshape( type, node, data, kids, skip_entry, put, put_at, skip_kid, kid, kid_at, true );
}

static wire_hamt* two( const wire_type* type, uint32_t data, const wire_hamt_entry* first, const wire_hamt_entry* second ) {
	wire_hamt* out = alloc( 2, 0 );
	out->data = data;
	out->entries[ 0 ] = *first;
	out->entries[ 1 ] = *second;
	entry_retain( type, first );
	entry_retain( type, second );
	return out;
}

static wire_hamt* pair( const wire_type* type, const wire_hamt_entry* left, const wire_hamt_entry* right, int shift ) {
	if( shift > 60 ) return two( type, 0, left, right );

	uint32_t a = ( left->hash >> shift ) & 31;
	uint32_t b = ( right->hash >> shift ) & 31;

	if( a == b ) {
		wire_hamt* out = alloc( 0, 1 );
		out->kids = 1u << a;
		kids_of( out )[ 0 ] = pair( type, left, right, shift + 5 );
		return out;
	}

	uint32_t data = ( 1u << a ) | ( 1u << b );
	return a < b ? two( type, data, left, right ) : two( type, data, right, left );
}

static bool same_key( const wire_type* type, const wire_hamt_entry* entry, uint64_t hash, wire_val key ) {
	return entry->hash == hash && wire_eq( type->field_types[ 0 ], entry->key, key );
}

static int32_t find_collision( const wire_type* type, const wire_hamt* node, wire_val key ) {
	for( int32_t i = 0; i < node->count; ++i ) {
		if( wire_eq( type->field_types[ 0 ], node->entries[ i ].key, key ) ) return i;
	}
	return -1;
}

const wire_val* wire_hamt_get( const wire_type* type, const wire_hamt* node, uint64_t hash, wire_val key ) {
	for( int shift = 0; node; shift += 5 ) {

		if( collision( node ) ) {
			int32_t i = find_collision( type, node, key );
			return i < 0 ? NULL : &node->entries[ i ].value;
		}

		uint32_t bit = 1u << ( ( hash >> shift ) & 31 );

		if( node->data & bit ) {
			const wire_hamt_entry* entry = &node->entries[ bits( node->data & ( bit - 1 ) ) ];
			return same_key( type, entry, hash, key ) ? &entry->value : NULL;
		}

		if( !( node->kids & bit ) ) return NULL;
		node = kids_of( node )[ bits( node->kids & ( bit - 1 ) ) ];
	}

	return NULL;
}

static wire_hamt* keep( wire_hamt* node ) {
	node->rc += 1;
	return node;
}

static wire_hamt* set( const wire_type* type, wire_hamt* node, const wire_hamt_entry* put, int shift, wire_hamt_change* change, wire_val* old ) {
	if( collision( node ) ) {
		int32_t i = find_collision( type, node, put->key );
		if( i < 0 ) {
			*change = WIRE_HAMT_ADDED;
			return rebuild( type, node, 0, 0, -1, put, node->count, -1, NULL, -1 );
		}
		*old = node->entries[ i ].value;
		if( wire_eq( type->item, *old, put->value ) ) return keep( node );
		*change = WIRE_HAMT_REPLACED;
		return rebuild( type, node, 0, 0, i, put, i, -1, NULL, -1 );
	}

	uint32_t bit = 1u << ( ( put->hash >> shift ) & 31 );
	int32_t i = bits( node->data & ( bit - 1 ) );
	int32_t j = bits( node->kids & ( bit - 1 ) );

	if( node->data & bit ) {
		const wire_hamt_entry* entry = &node->entries[ i ];
		if( same_key( type, entry, put->hash, put->key ) ) {
			*old = entry->value;
			if( wire_eq( type->item, *old, put->value ) ) return keep( node );
			*change = WIRE_HAMT_REPLACED;
			return rebuild( type, node, node->data, node->kids, i, put, i, -1, NULL, -1 );
		}
		*change = WIRE_HAMT_ADDED;
		wire_hamt* kid = pair( type, entry, put, shift + 5 );
		return rebuild( type, node, node->data & ~bit, node->kids | bit, i, NULL, -1, -1, kid, j );
	}

	if( node->kids & bit ) {
		wire_hamt* kid = kids_of( node )[ j ];
		wire_hamt* next = set( type, kid, put, shift + 5, change, old );
		if( next == kid ) {
			next->rc -= 1;
			return keep( node );
		}
		return rebuild( type, node, node->data, node->kids, -1, NULL, -1, j, next, j );
	}

	*change = WIRE_HAMT_ADDED;
	return rebuild( type, node, node->data | bit, node->kids, -1, put, i, -1, NULL, -1 );
}

wire_hamt* wire_hamt_set( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, wire_val value, wire_hamt_change* change, wire_val* old ) {
	wire_hamt_entry put = { hash, key, value };
	*change = WIRE_HAMT_SAME;
	if( node ) return set( type, node, &put, 0, change, old );
	*change = WIRE_HAMT_ADDED;
	return rebuild( type, &empty, 1u << ( hash & 31 ), 0, -1, &put, 0, -1, NULL, -1 );
}

static bool single( const wire_hamt* node ) {
	return node->count == 1 && node->nodes == 0;
}

static wire_hamt* drop( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, int shift, wire_hamt_change* change, wire_val* old ) {
	if( collision( node ) ) {
		int32_t i = find_collision( type, node, key );
		if( i < 0 ) return keep( node );
		*change = WIRE_HAMT_DROPPED;
		*old = node->entries[ i ].value;
		return rebuild( type, node, 0, 0, i, NULL, -1, -1, NULL, -1 );
	}

	uint32_t bit = 1u << ( ( hash >> shift ) & 31 );
	int32_t i = bits( node->data & ( bit - 1 ) );
	int32_t j = bits( node->kids & ( bit - 1 ) );

	if( node->data & bit ) {
		if( !same_key( type, &node->entries[ i ], hash, key ) ) return keep( node );
		*change = WIRE_HAMT_DROPPED;
		*old = node->entries[ i ].value;
		if( single( node ) ) return NULL;
		return rebuild( type, node, node->data & ~bit, node->kids, i, NULL, -1, -1, NULL, -1 );
	}

	if( !( node->kids & bit ) ) return keep( node );

	wire_hamt* kid = kids_of( node )[ j ];
	wire_hamt* next = drop( type, kid, hash, key, shift + 5, change, old );

	if( next == kid ) {
		next->rc -= 1;
		return keep( node );
	}

	if( !single( next ) ) return rebuild( type, node, node->data, node->kids, -1, NULL, -1, j, next, j );

	if( shift > 0 && node->count == 0 && node->nodes == 1 ) return next;

	wire_hamt* out = rebuild( type, node, node->data | bit, node->kids & ~bit, -1, &next->entries[ 0 ], i, j, NULL, -1 );
	wire_hamt_release( type, next );
	return out;
}

wire_hamt* wire_hamt_drop( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, wire_hamt_change* change, wire_val* old ) {
	*change = WIRE_HAMT_SAME;
	if( !node ) return NULL;
	return drop( type, node, hash, key, 0, change, old );
}

bool wire_hamt_eq( const wire_type* type, const wire_hamt* left, const wire_hamt* right ) {
	if( left == right ) return true;
	if( !left || !right ) return false;
	if( left->data != right->data || left->kids != right->kids ) return false;
	if( left->count != right->count || left->nodes != right->nodes ) return false;

	if( collision( left ) ) {
		for( int32_t i = 0; i < left->count; ++i ) {
			int32_t found = find_collision( type, right, left->entries[ i ].key );
			if( found < 0 || !wire_eq( type->item, left->entries[ i ].value, right->entries[ found ].value ) ) return false;
		}
		return true;
	}

	for( int32_t i = 0; i < left->count; ++i ) {
		const wire_hamt_entry* a = &left->entries[ i ];
		const wire_hamt_entry* b = &right->entries[ i ];
		if( !same_key( type, a, b->hash, b->key ) ) return false;
		if( !wire_eq( type->item, a->value, b->value ) ) return false;
	}

	wire_hamt** a = kids_of( left );
	wire_hamt** b = kids_of( right );
	for( int32_t i = 0; i < left->nodes; ++i ) {
		if( !wire_hamt_eq( type, a[ i ], b[ i ] ) ) return false;
	}

	return true;
}

int64_t wire_hamt_pairs( const wire_hamt* node, wire_val* out ) {
	if( !node ) return 0;

	int64_t len = 0;
	for( int32_t i = 0; i < node->count; ++i ) {
		out[ 2 * len ] = node->entries[ i ].key;
		out[ 2 * len + 1 ] = node->entries[ i ].value;
		++len;
	}

	wire_hamt** kids = kids_of( node );
	for( int32_t i = 0; i < node->nodes; ++i ) len += wire_hamt_pairs( kids[ i ], out + 2 * len );

	return len;
}

static wire_hamt* replace( const wire_type* type, wire_hamt* node, int32_t i, const wire_hamt_entry* put, wire_hamt_change* change, wire_val* old ) {
	wire_hamt_entry* entry = &node->entries[ i ];
	if( wire_eq( type->item, entry->value, put->value ) ) return node;
	*change = WIRE_HAMT_REPLACED;
	*old = entry->value;
	wire_retain( type->item, put->value );
	entry->value = put->value;
	return node;
}

static wire_hamt* set_any( const wire_type* type, wire_hamt* node, const wire_hamt_entry* put, int shift, wire_hamt_change* change, wire_val* old );

static wire_hamt* set_own( const wire_type* type, wire_hamt* node, const wire_hamt_entry* put, int shift, wire_hamt_change* change, wire_val* old ) {
	if( collision( node ) ) {
		int32_t i = find_collision( type, node, put->key );
		if( i >= 0 ) return replace( type, node, i, put, change, old );
		*change = WIRE_HAMT_ADDED;
		return moved( type, node, 0, 0, -1, put, node->count, -1, NULL, -1 );
	}

	uint32_t bit = 1u << ( ( put->hash >> shift ) & 31 );
	int32_t i = bits( node->data & ( bit - 1 ) );
	int32_t j = bits( node->kids & ( bit - 1 ) );

	if( node->data & bit ) {
		wire_hamt_entry* entry = &node->entries[ i ];
		if( same_key( type, entry, put->hash, put->key ) ) return replace( type, node, i, put, change, old );
		*change = WIRE_HAMT_ADDED;
		wire_hamt* kid = pair( type, entry, put, shift + 5 );
		entry_release( type, entry );
		return moved( type, node, node->data & ~bit, node->kids | bit, i, NULL, -1, -1, kid, j );
	}

	if( node->kids & bit ) {
		wire_hamt** kids = kids_of( node );
		kids[ j ] = set_any( type, kids[ j ], put, shift + 5, change, old );
		return node;
	}

	*change = WIRE_HAMT_ADDED;
	return moved( type, node, node->data | bit, node->kids, -1, put, i, -1, NULL, -1 );
}

static wire_hamt* set_any( const wire_type* type, wire_hamt* node, const wire_hamt_entry* put, int shift, wire_hamt_change* change, wire_val* old ) {
	if( node->rc == 1 ) return set_own( type, node, put, shift, change, old );
	wire_hamt* next = set( type, node, put, shift, change, old );
	if( next == node ) {
		node->rc -= 1;
		return node;
	}
	if( *change == WIRE_HAMT_REPLACED ) wire_retain( type->item, *old );
	wire_hamt_release( type, node );
	return next;
}

wire_hamt* wire_hamt_set_own( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, wire_val value, wire_hamt_change* change, wire_val* old ) {
	wire_hamt_entry put = { hash, key, value };
	*change = WIRE_HAMT_SAME;
	if( node ) return set_any( type, node, &put, 0, change, old );
	*change = WIRE_HAMT_ADDED;
	return rebuild( type, &empty, 1u << ( hash & 31 ), 0, -1, &put, 0, -1, NULL, -1 );
}

static wire_hamt* drop_any( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, int shift, wire_hamt_change* change, wire_val* old );

static wire_hamt* drop_own( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, int shift, wire_hamt_change* change, wire_val* old ) {
	if( collision( node ) ) {
		int32_t i = find_collision( type, node, key );
		if( i < 0 ) return node;
		*change = WIRE_HAMT_DROPPED;
		*old = node->entries[ i ].value;
		wire_release( type->field_types[ 0 ], node->entries[ i ].key );
		return moved( type, node, 0, 0, i, NULL, -1, -1, NULL, -1 );
	}

	uint32_t bit = 1u << ( ( hash >> shift ) & 31 );
	int32_t i = bits( node->data & ( bit - 1 ) );
	int32_t j = bits( node->kids & ( bit - 1 ) );

	if( node->data & bit ) {
		if( !same_key( type, &node->entries[ i ], hash, key ) ) return node;
		*change = WIRE_HAMT_DROPPED;
		*old = node->entries[ i ].value;
		wire_release( type->field_types[ 0 ], node->entries[ i ].key );
		if( single( node ) ) {
			node_free( node );
			return NULL;
		}
		return moved( type, node, node->data & ~bit, node->kids, i, NULL, -1, -1, NULL, -1 );
	}

	if( !( node->kids & bit ) ) return node;

	wire_hamt** kids = kids_of( node );
	wire_hamt* next = drop_any( type, kids[ j ], hash, key, shift + 5, change, old );

	if( *change == WIRE_HAMT_SAME ) return node;

	if( !single( next ) ) {
		kids[ j ] = next;
		return node;
	}

	if( shift > 0 && node->count == 0 && node->nodes == 1 ) {
		node_free( node );
		return next;
	}

	wire_hamt* out = moved( type, node, node->data | bit, node->kids & ~bit, -1, &next->entries[ 0 ], i, j, NULL, -1 );
	wire_hamt_release( type, next );
	return out;
}

static wire_hamt* drop_any( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, int shift, wire_hamt_change* change, wire_val* old ) {
	if( node->rc == 1 ) return drop_own( type, node, hash, key, shift, change, old );
	wire_hamt* next = drop( type, node, hash, key, shift, change, old );
	if( next == node ) {
		node->rc -= 1;
		return node;
	}
	if( *change == WIRE_HAMT_DROPPED ) wire_retain( type->item, *old );
	wire_hamt_release( type, node );
	return next;
}

wire_hamt* wire_hamt_drop_own( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, wire_hamt_change* change, wire_val* old ) {
	*change = WIRE_HAMT_SAME;
	if( !node ) return NULL;
	return drop_any( type, node, hash, key, 0, change, old );
}
