//The type references the introspection files spell their fields with - the __type shape the web client reads:  the scalars,
//an object by name, and NON_NULL / LIST around any type.  A file's `Mutation` holds its mutations as __schema{ mutationType }
//answers them (#429), each with its `args`, which the schema can't say of a command by its whole name;  `extend: true` adds
//its args to those of a table's own mutation.  Its `Query` holds the queries over no table, for queryType, the same way.  The loader cannot say NON_NULL around LIST, so a list an argument needs says so
//in its description.
{
	String:: { kind: "SCALAR", name: "String" },
	UInt:: { kind: "SCALAR", name: "UInt" },
	Boolean:: { kind: "SCALAR", name: "Boolean" },
	DateTime:: { kind: "SCALAR", name: "DateTime" },
	Float:: { kind: "SCALAR", name: "Float" },
	Json:: { kind: "SCALAR", name: "Json" }, //a value as /opc carries it:  a number, string, boolean, array or object.
	Object( name ):: { kind: "OBJECT", name: name },
	NonNull( t ):: { kind: "NON_NULL", name: null, ofType: t },
	List( t ):: { kind: "LIST", name: null, ofType: t }
}