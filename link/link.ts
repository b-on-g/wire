namespace $ {

	export function $wire_link( text: string ) {
		return [ ... text.matchAll( /^[ \t]*#[ \t]*pragma[ \t]+comment[ \t]*\([ \t]*(lib|linker)[ \t]*,[ \t]*"([^"]*)"[ \t]*\)/gm ) ].map( ([ , kind, value ])=> kind === 'lib'
			? `-l${ value.replace( /\.lib$/i, '' ) }`
			: `-Wl,--${ value.slice( 1 ).split( ':' ).join( ',' ) }` )
	}

}
