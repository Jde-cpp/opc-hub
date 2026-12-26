//ql-review3 #28: three ql sites narrowed an exception to a base type on its way out - InsertAwait::InsertFailure and
//PurgeAwait::After took theirs *by value*, and SelectAwait::await_resume rethrew `*p` through the up<runtime_error>'s static
//type.  Every Jde exception's runtime_error base is runtime_error{""}, so a sliced one arrives with an empty what() and the
//base 500, losing DBException's classification: a duplicate-key createUser looked like a server fault instead of a 409.
#include "gtest/gtest.h"
#include <jde/db/DBException.h>
#include <jde/access/AccessException.h>
#include "globals.h"

#define let const auto

namespace Jde::Access::Tests{
	//the write-up's own case: two users with the same natural key.
	TEST( ExceptionDetailTests, DuplicateInsertKeepsItsDbClassification ){
		let root = GetRoot();
		let slug = "review28-duplicate";
		let existing = UserPK{ GetId(GetUser(slug, root)) };
		let m = "mutation createUser( name:\""+string{slug}+"\", slug:\""+string{slug}+"\", providerId:1 )";
		try{
			QL().QuerySync<jvalue>( m, {}, root );
			ADD_FAILURE() << "the duplicate was accepted";
		}
		catch( const Exception& e ){
			EXPECT_FALSE( string{e.what()}.empty() ) << "sliced to runtime_error{\"\"}";
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::Conflict ) << e.what();//DBException::HttpStatus maps Duplicate -> 409.
			EXPECT_NE( dynamic_cast<const DB::DBException*>(&e), nullptr ) << "the dynamic type did not survive: " << e.what();
		}
		PurgeUser( existing, root );
	}

	//access-review4 #6:  std::current_exception copies on Windows, and an exception with no copy constructor was copied byte for
	//byte, its buffers freed twice.  Without the constructor this does not compile.
	TEST( ExceptionDetailTests, AnAccessExceptionsCopyIsSilentAndKeepsItsState ){
		const Access::AccessException e{ SRCE_CUR, UserPK{7}, ELogLevel::Trace, EHttpStatus::Unauthorized, "denied '{}'", "roles" };
		const Access::AccessException copy{ e };
		EXPECT_EQ( copy.Level(), ELogLevel::NoLog ) << "the original logs";
		EXPECT_EQ( copy.HttpStatus(), EHttpStatus::Unauthorized );
		EXPECT_EQ( copy.Executer, UserPK{7} );
		EXPECT_STREQ( copy.what(), "denied 'roles'" );
	}
}