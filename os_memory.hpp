#pragma once

#include <cstddef>

#if defined( _WIN32 )
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

namespace os_memory {

inline std::size_t pageSize()
{
#if defined( _WIN32 )
    SYSTEM_INFO info;
    GetSystemInfo( &info );
    return static_cast<std::size_t>( info.dwPageSize );
#else
    const long size = sysconf( _SC_PAGESIZE );
    return size > 0 ? static_cast<std::size_t>( size ) : 4096;
#endif
}

inline std::size_t alignUp( std::size_t value, std::size_t alignment )
{
    return ( value + alignment - 1 ) / alignment * alignment;
}

inline void* allocate( std::size_t size )
{
#if defined( _WIN32 )
    return VirtualAlloc( nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE );
#else
    void* memory = mmap( nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );
    return memory == MAP_FAILED ? nullptr : memory;
#endif
}

inline void release( void* memory, std::size_t size )
{
#if defined( _WIN32 )
    (void)size;
    VirtualFree( memory, 0, MEM_RELEASE );
#else
    munmap( memory, size );
#endif
}

} // namespace os_memory
