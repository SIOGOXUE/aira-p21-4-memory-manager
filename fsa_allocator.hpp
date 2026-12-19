#pragma once

#include "allocator_stats.hpp"
#include "os_memory.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

#ifndef NDEBUG
#include <iomanip>
#include <iostream>
#endif

class FsaAllocator
{
public:
    static constexpr std::size_t MIN_BLOCK_SIZE = 16;
    static constexpr std::size_t MAX_BLOCK_SIZE = 512;
    static constexpr std::size_t CLASS_COUNT = 6;

    FsaAllocator() = default;

    ~FsaAllocator()
    {
        assert( !m_initialized && "destroy() must be called before destruction" );
    }

    FsaAllocator( const FsaAllocator& ) = delete;
    FsaAllocator& operator=( const FsaAllocator& ) = delete;

    void init()
    {
        assert( !m_initialized && "FSA allocator is already initialized" );

        for ( std::size_t classIndex = 0; classIndex < CLASS_COUNT; ++classIndex )
        {
            const std::size_t blockSize = blockSizeFor( classIndex );
            Pool& pool = m_pools[ classIndex ];
            createChunk( pool, blockSize );
        }

        m_initialized = true;
    }

    void destroy()
    {
        assert( m_initialized && "FSA allocator is not initialized" );
        assert( usedBlocks() == 0 && "FSA memory leak detected" );
        
        for ( Pool& pool : m_pools )
        {
            for ( Chunk* chunk = pool.chunks; chunk != nullptr; )
            {
                Chunk* const next = chunk->next;
                os_memory::release( chunk, chunk->size );
                chunk = next;
            }
            pool = Pool();
        }

        m_initialized = false;
    }

    void* alloc( std::size_t size )
    {
        assert( m_initialized && "FSA allocator is not initialized" );
        assert( size > 0 && size <= MAX_BLOCK_SIZE );

        const std::size_t classIndex = classFor( size );
        const std::size_t blockSize = blockSizeFor( classIndex );
        Pool& pool = m_pools[ classIndex ];

        if ( pool.freeList == nullptr )
            if ( !createChunk( pool, blockSize ) )
                return nullptr;

        FreeNode* const node = pool.freeList;
        pool.freeList = node->next;

        Chunk* const chunk = node->chunk;
        const std::size_t index = static_cast<std::size_t>( reinterpret_cast<char*>( node ) - chunkBlocks( chunk ) ) / blockSize;
        markUsed( chunk, index, true );
        ++pool.usedCount;
        ++pool.requests;
        pool.requestedBytes += size;
        return node;
    }

    bool free( void* p )
    {
        assert( m_initialized && "FSA allocator is not initialized" );
        if ( p == nullptr )
            return false;

        const std::uintptr_t address = reinterpret_cast<std::uintptr_t>( p );
        for ( std::size_t classIndex = 0; classIndex < CLASS_COUNT; ++classIndex )
        {
            Pool& pool = m_pools[ classIndex ];
            const std::size_t blockSize = blockSizeFor( classIndex );
            for ( Chunk* chunk = pool.chunks; chunk != nullptr; chunk = chunk->next )
            {
                const std::uintptr_t begin = reinterpret_cast<std::uintptr_t>( chunkBlocks( chunk ) );
                const std::uintptr_t end = begin + chunk->count * blockSize;
                if ( address < begin || address >= end )
                    continue;

                const std::size_t offset = static_cast<std::size_t>( address - begin );
                assert( offset % blockSize == 0 && "pointer is not an FSA block start" );
                const std::size_t index = offset / blockSize;
                assert( isBlockUsed( chunk, index ) && "double free or invalid FSA block" );

                markUsed( chunk, index, false );
                --pool.usedCount;
                FreeNode* const node = static_cast<FreeNode*>( p );
                node->next = pool.freeList;
                node->chunk = chunk;
                pool.freeList = node;
                ++pool.frees;
                pool.freedBytes += blockSize;
                return true;
            }
        }
        return false;
    }

    std::size_t usedBlocks() const
    {
        std::size_t count = 0;
        for ( const Pool& pool : m_pools )
            count += pool.usedCount;
        return count;
    }

    std::size_t freeBlocks() const
    {
        std::size_t count = 0;
        for ( const Pool& pool : m_pools )
            count += pool.blockCount - pool.usedCount;
        return count;
    }

    AllocatorStats stats() const
    {
        AllocatorStats total;
        for ( const Pool& pool : m_pools )
        {
            total.requests += pool.requests;
            total.frees += pool.frees;
            total.requestedBytes += pool.requestedBytes;
            total.freedBytes += pool.freedBytes;
        }
        return total;
    }

    std::size_t osBlockCount() const
    {
        std::size_t count = 0;
        for ( const Pool& pool : m_pools )
        {
            for ( const Chunk* chunk = pool.chunks; chunk != nullptr; chunk = chunk->next )
                ++count;
        }
        return count;
    }

    std::size_t osBytes() const
    {
        std::size_t bytes = 0;
        for ( const Pool& pool : m_pools )
        {
            for ( const Chunk* chunk = pool.chunks; chunk != nullptr; chunk = chunk->next )
                bytes += chunk->size;
        }
        return bytes;
    }

#ifndef NDEBUG
    void dumpStat() const
    {
        assert( m_initialized && "FSA allocator is not initialized" );

        std::cout << "  FSA:\n";
        std::cout << "    block  chunks    blocks      used      free  requests     frees  requested    freed\n";
        for ( std::size_t classIndex = 0; classIndex < CLASS_COUNT; ++classIndex )
        {
            const Pool& pool = m_pools[ classIndex ];
            std::size_t chunkCount = 0;
            for ( const Chunk* chunk = pool.chunks; chunk != nullptr; chunk = chunk->next )
                ++chunkCount;

            std::cout << std::setw( 9 ) << blockSizeFor( classIndex )
                      << std::setw( 8 ) << chunkCount
                      << std::setw( 10 ) << pool.blockCount
                      << std::setw( 10 ) << pool.usedCount
                      << std::setw( 10 ) << pool.blockCount - pool.usedCount
                      << std::setw( 10 ) << pool.requests
                      << std::setw( 10 ) << pool.frees
                      << std::setw( 11 ) << pool.requestedBytes
                      << std::setw( 9 ) << pool.freedBytes << '\n';
        }

        std::size_t maxRequests = 0;
        for ( const Pool& pool : m_pools )
        {
            if ( pool.requests > maxRequests )
                maxRequests = pool.requests;
        }

        std::cout << "  FSA request histogram:\n";
        for ( std::size_t classIndex = 0; classIndex < CLASS_COUNT; ++classIndex )
        {
            const Pool& pool = m_pools[ classIndex ];
            std::size_t barLength = 0;
            if ( maxRequests > 0 )
                barLength = pool.requests * HISTOGRAM_WIDTH / maxRequests;
            if ( pool.requests > 0 && barLength == 0 )
                barLength = 1;

            std::cout << std::setw( 9 ) << blockSizeFor( classIndex ) << " | ";
            for ( std::size_t i = 0; i < barLength; ++i )
                std::cout << '#';
            std::cout << ' ' << pool.requests << '\n';
        }
    }

    void dumpBlocks() const
    {
        assert( m_initialized && "FSA allocator is not initialized" );
        for ( std::size_t classIndex = 0; classIndex < CLASS_COUNT; ++classIndex )
        {
            const Pool& pool = m_pools[ classIndex ];
            const std::size_t blockSize = blockSizeFor( classIndex );
            for ( const Chunk* chunk = pool.chunks; chunk != nullptr; chunk = chunk->next )
            {
                const char* const blocks =
                    reinterpret_cast<const char*>( chunk ) + chunk->blocksOffset;
                for ( std::size_t index = 0; index < chunk->count; ++index )
                {
                    if ( isBlockUsed( chunk, index ) )
                    {
                        std::cout << "    " << static_cast<const void*>( blocks + index * blockSize )
                                  << ' ' << blockSize << " FSA\n";
                    }
                }
            }
        }
    }

    void dumpOsBlocks() const
    {
        assert( m_initialized && "FSA allocator is not initialized" );
        for ( std::size_t classIndex = 0; classIndex < CLASS_COUNT; ++classIndex )
        {
            const Pool& pool = m_pools[ classIndex ];
            for ( const Chunk* chunk = pool.chunks; chunk != nullptr; chunk = chunk->next )
            {
                std::cout << "    " << static_cast<const void*>( chunk ) << ' ' << chunk->size
                          << " FSA " << blockSizeFor( classIndex ) << '\n';
            }
        }
    }
#endif

private:
    struct alignas( 8 ) Chunk
    {
        Chunk* next;
        std::size_t size;
        std::size_t count;
        std::size_t blocksOffset;
    };

    struct alignas( 8 ) FreeNode
    {
        FreeNode* next;
        Chunk* chunk;
    };

    struct Pool
    {
        Chunk* chunks = nullptr;
        FreeNode* freeList = nullptr;
        std::size_t blockCount = 0;
        std::size_t usedCount = 0;
        std::size_t requests = 0;
        std::size_t frees = 0;
        std::size_t requestedBytes = 0;
        std::size_t freedBytes = 0;
    };

    static constexpr std::size_t CHUNK_SIZE = 64 * 1024;
    static constexpr std::size_t ALLOC_ALIGNMENT = 8;

#ifndef NDEBUG
    static constexpr std::size_t HISTOGRAM_WIDTH = 40;
#endif

    static std::size_t blockSizeFor( std::size_t classIndex )
    {
        return MIN_BLOCK_SIZE << classIndex;
    }

    static std::size_t classFor( std::size_t size )
    {
        std::size_t classIndex = 0;
        while ( blockSizeFor( classIndex ) < size )
            ++classIndex;
        return classIndex;
    }

    static char* chunkBlocks( Chunk* chunk )
    {
        return reinterpret_cast<char*>( chunk ) + chunk->blocksOffset;
    }

    static void markUsed( Chunk* chunk, std::size_t index, bool used )
    {
        std::uint64_t& word = reinterpret_cast<std::uint64_t*>( chunk + 1 )[ index / 64 ];
        const std::uint64_t mask = std::uint64_t( 1 ) << ( index % 64 );
        if ( used )
            word |= mask;
        else
            word &= ~mask;
    }

    static bool isBlockUsed( const Chunk* chunk, std::size_t index )
    {
        const std::uint64_t word = reinterpret_cast<const std::uint64_t*>( chunk + 1 )[ index / 64 ];
        return ( word & ( std::uint64_t( 1 ) << ( index % 64 ) ) ) != 0;
    }

    bool createChunk( Pool& pool, std::size_t blockSize )
    {
        const std::size_t size = os_memory::alignUp( CHUNK_SIZE, os_memory::pageSize() );
        Chunk* const chunk = static_cast<Chunk*>( os_memory::allocate( size ) );
        if ( chunk == nullptr )
            return false;

        const std::size_t maxBlocks = ( size - sizeof( Chunk ) ) / blockSize;
        const std::size_t bitmapWords = ( maxBlocks + 63 ) / 64;
        chunk->next = pool.chunks;
        chunk->size = size;
        chunk->blocksOffset = os_memory::alignUp( sizeof( Chunk ) + bitmapWords * sizeof( std::uint64_t ), ALLOC_ALIGNMENT );
        chunk->count = ( size - chunk->blocksOffset ) / blockSize;

        std::memset( chunk + 1, 0, bitmapWords * sizeof( std::uint64_t ) );

        char* const blocks = chunkBlocks( chunk );
        for ( std::size_t index = chunk->count; index > 0; --index )
        {
            FreeNode* const node = reinterpret_cast<FreeNode*>(
                blocks + ( index - 1 ) * blockSize );
            node->next = pool.freeList;
            node->chunk = chunk;
            pool.freeList = node;
        }
        pool.chunks = chunk;
        pool.blockCount += chunk->count;
        return true;
    }

private:
    bool m_initialized = false;
    Pool m_pools[ CLASS_COUNT ];
};
