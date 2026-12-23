#include <jde/fwk/io/durable.h>
#include <thread>
#include <absl/container/flat_hash_set.h>
#include <jde/fwk/io/file.h>
#ifdef _WIN32
	#include <windows.h>
#else
	#include <cstdio>
	#include <fcntl.h>
	#include <sys/file.h>
	#include <sys/stat.h>
	#include <unistd.h>
#endif

#define let const auto

namespace Jde{
	namespace{
#ifdef _WIN32
		Ξ closed()ι->void*{ return INVALID_HANDLE_VALUE; }
		Ξ lastError()ι->uint32{ return ::GetLastError(); }
#else
		Ξ closed()ι->int{ return -1; }
		Ξ lastError()ι->uint32{ return (uint32)errno; }
#endif
		//With the OS's code for the call that just failed.
		Ω failed( const fs::path& path, sv call, SL sl )ι->IO::IOException{
			let code = lastError();
			return IO::Failed( path, code, string{call}, sl );
		}
		//TryLock's tries before it gives up on a path deleted under it, or one whose stat and fstat never agree:  a try is
		//lost only to a holder's delete between its making dir and its lock, so contention seldom costs a second.
		constexpr uint lockTries = 64;
		Ω lockLost( const fs::path& file, SL sl )ι->IO::IOException{
			return IO::IOException{ sl, file, ELogLevel::Error, "was gone, or another file than the one locked, at each of {} tries", lockTries };
		}
		//Makes TryLock's dir, false where a holder deleted it as it let go, or another made it, as create_directories
		//looked:  libc++'s answers EEXIST where its mkdir found dir and its stat after did not.  With deniedIsLost, false
		//too where it was refused, after a pause for the delete to end:  Windows' answer for a dir pending a holder's delete.
		Ω makeLockDir( const fs::path& dir, bool deniedIsLost, SL sl )ε->bool{
			std::error_code ec;
			fs::create_directories( dir, ec );
			if( !ec )
				return true;
			if( deniedIsLost && ec==std::errc::permission_denied ){
				std::this_thread::sleep_for( 1ms );
				return false;
			}
			std::error_code statusEc;
			let now = fs::status( dir, statusEc );
			if( (ec==std::errc::file_exists || ec==std::errc::no_such_file_or_directory) && (now.type()==fs::file_type::not_found || fs::is_directory(now)) )
				return false;
			throw IO::Failed( dir, ec, sl );
		}
	}
	α IO::Failed( const fs::path& path, uint32 code, string call, SL sl )ι->IOException{
		IOException e{ path, code, move(call), sl };
		e.SetLevel( ELogLevel::Error );
		return e;
	}
	α IO::Failed( const fs::path& path, const std::error_code& ec, SL sl )ι->IOException{
		return IO::Failed( path, (uint32)ec.value(), ec.message(), sl );
	}
	α IO::RemoveTemp( const fs::path& temp )ι->bool{
		std::error_code ec;
		return fs::symlink_status( temp, ec ).type()==fs::file_type::regular && fs::remove( temp, ec );
	}
namespace IO{
	PathLock::PathLock( PathLock&& x )ι:
		_handle{ std::exchange(x._handle, closed()) }
	{}
}
#ifdef _WIN32
	α IO::CreateDirsForWrite( const fs::path& directory, SL sl )ε->void{
		IO::CreateDirs( directory, sl );
	}
	α IO::SyncDirs( const fs::path&, const fs::path&, SL )ε->void{}
	α IO::SyncFile( const fs::path& file, SL sl )ε->void{
		let handle = ::CreateFileW( file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
		if( handle==INVALID_HANDLE_VALUE )
			throw failed( file, "CreateFile", sl );
		let code = ::FlushFileBuffers( handle ) ? 0 : lastError();
		::CloseHandle( handle );
		if( code )
			throw Failed( file, code, "FlushFileBuffers", sl );
	}
	α IO::Replace( const fs::path& from, const fs::path& to, SL sl )ε->void{
		//POSIX semantics:  MoveFileEx is refused a target someone has open, even one opened FILE_SHARE_DELETE.
		let handle = ::CreateFileW( from.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
		if( handle==INVALID_HANDLE_VALUE )
			throw failed( from, "CreateFile", sl );
		let& target = to.native();
		let size = sizeof( FILE_RENAME_INFO )+target.size()*sizeof( wchar_t );//FileName[1] holds the terminator.
		vector<std::byte> buffer( size );
		auto& info = *reinterpret_cast<FILE_RENAME_INFO*>( buffer.data() );
		info.Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
		info.FileNameLength = (DWORD)( target.size()*sizeof(wchar_t) );
		std::copy( target.begin(), target.end(), info.FileName );
		let renamed = ::SetFileInformationByHandle( handle, FileRenameInfoEx, &info, (DWORD)size );
		let code = lastError();
		::CloseHandle( handle );
		if( renamed )
			return;
		//No POSIX rename:  FAT32, exFAT, a share without it, or Windows before 1607.  MoveFileEx, refused a target someone has open.
		if( code!=ERROR_INVALID_PARAMETER && code!=ERROR_NOT_SUPPORTED && code!=ERROR_INVALID_FUNCTION )
			throw Failed( to, code, "SetFileInformationByHandle", sl );
		if( !::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) )
			throw failed( to, "MoveFileEx", sl );
	}
namespace IO{
	α PathLock::TryLock( const fs::path& dir, sv lockFileName, SL sl )ε->optional<PathLock>{
		let file = dir/lockFileName;
		for( uint i=0; i<lockTries; ++i ){
			//A holder's delete in flight is refused:  the file or dir pending deletion, or the file open for it.  A pause lets
			//it end, where on a slow disk every try could fall inside one delete.  On the last try, a refusal is taken as the
			//path's own, and thrown with its code.
			let deniedIsLost = i+1<lockTries;
			if( !makeLockDir(dir, deniedIsLost, sl) )
				continue;
			//Shared, so a second holder gets as far as the lock, whose refusal can only mean that it is held.  Not
			//FILE_SHARE_DELETE, so no holder's file is deleted under it.
			let handle = ::CreateFileW( file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
			if( handle==INVALID_HANDLE_VALUE ){
				let code = lastError();
				if( code==ERROR_PATH_NOT_FOUND )//dir, deleted by a holder as it let go, since makeLockDir found it.
					continue;
				if( deniedIsLost && (code==ERROR_ACCESS_DENIED || code==ERROR_SHARING_VIOLATION) ){
					std::this_thread::sleep_for( 1ms );
					continue;
				}
				throw Failed( file, code, "CreateFile", sl );
			}
			OVERLAPPED at{};
			if( !::LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at) ){
				let code = lastError();
				::CloseHandle( handle );
				if( code==ERROR_LOCK_VIOLATION || code==ERROR_IO_PENDING )
					return nullopt;
				throw Failed( file, code, "LockFileEx", sl );
			}
			return PathLock{ handle };
		}
		throw lockLost( file, sl );
	}
	PathLock::~PathLock(){
		if( _handle!=closed() )
			::CloseHandle( _handle );//which drops the lock.
	}
}
#else
	α IO::CreateDirsForWrite( const fs::path&, SL )ε->void{}

	Ω syncDirectory( const fs::path& dir, SL sl )ε->void{
		let fd = ::open( dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC );
		if( fd==-1 )
			throw failed( dir, "open", sl );
		let code = ::fsync( fd )==-1 ? lastError() : 0;
		::close( fd );
		if( code && code!=EINVAL )//EINVAL is a file system with no directory fsync, which has nothing to lose.
			throw IO::Failed( dir, code, "fsync", sl );
	}
	//relative's own directory each time, for the names it gains.  Above it, each directory's name once per process:  the
	//owners share their days' directories, and a name, once durable, stays so.
	α IO::SyncDirs( const fs::path& root, const fs::path& relative, SL sl )ε->void{
		static absl::Mutex mutex;
		static absl::flat_hash_set<string> named ABSL_GUARDED_BY( mutex );
		syncDirectory( root/relative, sl );
		for( auto dir = relative; !dir.empty(); dir = dir.parent_path() ){
			let path = ( root/dir ).string();
			{
				ul _{ mutex };
				if( named.contains(path) )
					break;//and those above it, synced with it.
			}
			syncDirectory( root/dir.parent_path(), sl );
			ul _{ mutex };
			named.insert( path );
		}
	}

	α IO::SyncFile( const fs::path& file, SL sl )ε->void{
		let fd = ::open( file.c_str(), O_RDONLY | O_CLOEXEC );
		if( fd==-1 )
			throw failed( file, "open", sl );
		let code = ::fdatasync( fd )==-1 ? lastError() : 0;
		::close( fd );
		if( code )
			throw IO::Failed( file, code, "fdatasync", sl );
	}

	α IO::Replace( const fs::path& from, const fs::path& to, SL sl )ε->void{
		if( ::rename(from.c_str(), to.c_str())==-1 )
			throw failed( to, "rename", sl );
	}
namespace IO{
	α PathLock::TryLock( const fs::path& dir, sv lockFileName, SL sl )ε->optional<PathLock>{
		let file = dir/lockFileName;
		for( uint i=0; i<lockTries; ++i ){
			if( !makeLockDir(dir, false, sl) )
				continue;
			let fd = ::open( file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0666 );
			if( fd==-1 ){
				if( lastError()==ENOENT )//dir, deleted by a holder as it let go, since makeLockDir found it.
					continue;
				throw failed( file, "open", sl );
			}
			//Held by the open file, not the process, so a second open of the path is refused in this process as in another.
			if( ::flock(fd, LOCK_EX | LOCK_NB)==-1 ){
				let code = lastError();
				::close( fd );
				if( code==EWOULDBLOCK )
					return nullopt;
				throw Failed( file, code, "flock", sl );
			}
			//Where a holder deleted the file and let go of it after this opened it, the lock is of a file no other opens
			//again, and refuses none:  the path's own is taken instead, as by one that opened it after.
			struct stat held, named;
			if( ::fstat(fd, &held)==-1 ){
				let code = lastError();
				::close( fd );
				throw Failed( file, code, "fstat", sl );
			}
			let found = ::stat( file.c_str(), &named )==0;
			if( found && named.st_dev==held.st_dev && named.st_ino==held.st_ino )
				return PathLock{ fd };
			let code = lastError();//stat's, where it found none.
			::close( fd );
			if( !found && code!=ENOENT )
				throw Failed( file, code, "stat", sl );
		}
		throw lockLost( file, sl );
	}
	PathLock::~PathLock(){
		if( _handle!=closed() )
			::close( _handle );//which drops the lock.
	}
}
#endif
}