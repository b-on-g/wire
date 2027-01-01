namespace $ {

	export class $wire_bundle extends $bog_build2_bundle {

		@ $mol_mem_key
		slice_artifacts( slice: $bog_build2_package_slice ) {
			if( slice.prefix() !== 'node' ) return []
			const test = slice.pack().slice( this.$.$bog_build2_package_slice_node_test )
			return [ ... this.native( slice ), ... this.test( test ) ]
		}

		program( slice: $bog_build2_package_slice, mode: 'test' | 'native' ) {
			const root = this.root().dir()
			const modules = [ ... slice.files() ]
				.filter( file => /\.wire$/.test( file.name() ) )
				.map( file => $wire_parse( file.text(), file.relate( root ) ) )

			if( !modules.length ) return null

			const check = new $wire_check( modules )
			if( check.errors.length ) {
				$mol_fail( new $mol_error_mix( `wire: ${ check.errors.length } errors`, {}, ... check.errors ) )
			}

			const code = new $wire_emit( check ).program( mode, slice.pack().dir().relate( root ) )
			return /\nint main\(/.test( code ) ? code : null
		}

		compile( slice: $bog_build2_package_slice, mode: 'test' | 'native', target: $bog_build2_file ) {
			const code = this.program( slice, mode )
			if( !code ) return null

			const out = slice.pack().output().resolve( `wire/${ mode }` )
			const rt = this.root().pack( this.root().dir().resolve( 'wire/rt' ) ).dir()
			const platform = rt.resolve( 'posix' )
			const runtime = [ ... rt.sub(), ... platform.sub() ].filter( file => /^[a-z0-9][^.]*\.c$/i.test( file.name() ) )

			const dirs = new Set( [ ... slice.files() ].filter( file => /\.wire$/.test( file.name() ) ).map( file => file.parent() ) )
			const natives = [ ... dirs ].flatMap( dir => dir.sub() ).filter( file => /^[a-z0-9].*\.c$/i.test( file.name() ) && !/\.web\./.test( file.name() ) && ( mode === 'test' || !/\.test\./.test( file.name() ) ) )
			for( const file of [ ... rt.sub(), ... natives ] ) if( /^[a-z0-9].*\.[ch]$/i.test( file.name() ) ) file.text()
			for( const file of runtime ) file.text()

			out.resolve( 'main.c' ).text( code )

			const links = [ ... new Set( natives.filter( file => file.text().includes( '#pragma comment' ) ).flatMap( file => $wire_link( String( this.$.$mol_run.spawn({ command: [ 'zig', 'cc', '-std=c11', `-I${ rt.path() }`, `-I${ platform.path() }`, '-E', file.path() ], dir: out.path() }).stdout ) ) ) ) ]

			this.run( out, [ 'zig', 'cc', '-std=c11', mode === 'test' ? '-O1' : '-O2', `-I${ rt.path() }`, `-I${ platform.path() }`, '-o', target.path(), 'main.c', ... [ ... runtime, ... natives ].map( file => file.path() ), ... links ] )
			return out.resolve( 'main.c' )
		}

		native( slice: $bog_build2_package_slice ) {
			const start = Date.now()
			const target = slice.pack().output().resolve( 'native' )
			const source = this.compile( slice, 'native', target )
			if( !source ) return []
			this.log( target, Date.now() - start )
			return [ source, target ]
		}

		test( slice: $bog_build2_package_slice ) {
			const start = Date.now()
			const target = slice.pack().output().resolve( 'wire/test/test' )
			const source = this.compile( slice, 'test', target )
			if( !source ) return []
			this.run( target.parent(), [ './test' ] )
			this.log( target, Date.now() - start )
			return [ source, target ]
		}

		run( dir: $bog_build2_file, command: string[] ) {
			this.$.$bog_build2_file.unwatched( ()=> this.$.$mol_run.spawn({ command, dir: dir.path() }), dir.path() )
		}

	}

	$bog_build2_root.plugin( $wire_bundle )

}
