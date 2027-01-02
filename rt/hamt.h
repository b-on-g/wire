#pragma once

#include "rt.h"

typedef struct {
	uint64_t hash;
	wire_val key;
	wire_val value;
} wire_hamt_entry;

typedef struct wire_hamt wire_hamt;

struct wire_hamt {
	int64_t rc;
	uint32_t data;
	uint32_t kids;
	int32_t count;
	int32_t nodes;
	wire_hamt_entry entries[];
};

typedef enum {
	WIRE_HAMT_SAME,
	WIRE_HAMT_REPLACED,
	WIRE_HAMT_ADDED,
	WIRE_HAMT_DROPPED,
} wire_hamt_change;

void wire_hamt_retain( wire_hamt* node );
void wire_hamt_release( const wire_type* type, wire_hamt* node );
const wire_val* wire_hamt_get( const wire_type* type, const wire_hamt* node, uint64_t hash, wire_val key );
wire_hamt* wire_hamt_set( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, wire_val value, wire_hamt_change* change, wire_val* old );
wire_hamt* wire_hamt_drop( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, wire_hamt_change* change, wire_val* old );
wire_hamt* wire_hamt_set_own( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, wire_val value, wire_hamt_change* change, wire_val* old );
wire_hamt* wire_hamt_drop_own( const wire_type* type, wire_hamt* node, uint64_t hash, wire_val key, wire_hamt_change* change, wire_val* old );
bool wire_hamt_eq( const wire_type* type, const wire_hamt* left, const wire_hamt* right );
int64_t wire_hamt_pairs( const wire_hamt* node, wire_val* out );
