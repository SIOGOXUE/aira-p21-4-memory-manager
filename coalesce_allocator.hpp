#pragma once

#include "allocator_stats.hpp"
#include "os_memory.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <new>

#ifndef NDEBUG
#include <iostream>
#endif

class CoalesceAllocator
{
public:
    CoalesceAllocator() = default;

    ~CoalesceAllocator()
    {
        assert( !m_initialized && "destroy() must be called before destruction" );
    }

    CoalesceAllocator( const CoalesceAllocator& ) = delete;
    CoalesceAllocator& operator=( const CoalesceAllocator& ) = delete;

    void init()
    {
        assert( !m_initialized && "coalescing allocator is already initialized" );

        createSegment( 0 );

        m_initialized = true;
    }

    void destroy()
    {
        assert( m_initialized && "coalescing allocator is not initialized" );
        assert( m_usedBlocks == 0 && "coalescing memory leak detected" );
        
        for ( Segment* segment = m_segments; segment != nullptr; )
        {
            Segment* const next = segment->next;
            os_memory::release( segment, segment->size );
            segment = next;
        }
        m_segments = nullptr;
        m_freeList = nullptr;
        m_usedBlocks = 0;
        m_freeBlocks = 0;
        m_stats = AllocatorStats();

        m_initialized = false;
    }

    void* alloc( std::size_t size )
    {
        assert( m_initialized && "coalescing allocator is not initialized" );
        assert( size > 0 );

        std::size_t required = os_memory::alignUp( size, ALLOC_ALIGNMENT ) + sizeof( BlockHeader ) + sizeof( BlockFooter );
        if ( required < MIN_BLOCK_SIZE )
            required = MIN_BLOCK_SIZE;

        BlockHeader* block = findFreeBlock( required );
        if ( block == nullptr )
        {
            if ( !createSegment( required ) )
                return nullptr;
            block = findFreeBlock( required );
        }
        assert( block != nullptr );

        removeFreeBlock( block );
        std::size_t blockSize = block->sizeAndFlags & ~USED_FLAG;
        if ( blockSize - required >= MIN_BLOCK_SIZE )
        {
            const std::size_t remainderSize = blockSize - required;
            BlockHeader* const remainder = reinterpret_cast<BlockHeader*>( reinterpret_cast<char*>( block ) + required );
            remainder->sizeAndFlags = remainderSize;
            footer( remainder, remainderSize )->size = remainderSize;
            insertFreeBlock( remainder );
            blockSize = required;
        }

        block->sizeAndFlags = blockSize | USED_FLAG;
        footer( block, blockSize )->size = blockSize;
        ++m_usedBlocks;
        ++m_stats.requests;
        m_stats.requestedBytes += size;
        return block + 1;
    }

    bool free( void* p )
    {
        assert( m_initialized && "coalescing allocator is not initialized" );
        if ( p == nullptr )
            return false;

        Segment* const segment = findSegment( p );
        if ( segment == nullptr )
            return false;

        BlockHeader* header = reinterpret_cast<BlockHeader*>(
            reinterpret_cast<char*>( p ) - sizeof( BlockHeader ) );
        assert( ( header->sizeAndFlags & USED_FLAG ) != 0 &&
                "double free or invalid coalescing block" );

        std::size_t size = header->sizeAndFlags & ~USED_FLAG;
        const std::size_t capacity =
            size - sizeof( BlockHeader ) - sizeof( BlockFooter );
        char* const blocksStart = reinterpret_cast<char*>( segment ) + sizeof( Segment );
        char* const segmentEnd = reinterpret_cast<char*>( segment ) + segment->size;

        char* const nextAddress = reinterpret_cast<char*>( header ) + size;
        if ( nextAddress < segmentEnd )
        {
            BlockHeader* const next = reinterpret_cast<BlockHeader*>( nextAddress );
            if ( ( next->sizeAndFlags & USED_FLAG ) == 0 )
            {
                removeFreeBlock( next );
                size += next->sizeAndFlags;
            }
        }

        if ( reinterpret_cast<char*>( header ) > blocksStart )
        {
            const BlockFooter* const previousFooter = reinterpret_cast<const BlockFooter*>( reinterpret_cast<char*>( header ) - sizeof( BlockFooter ) );
            BlockHeader* const previous = reinterpret_cast<BlockHeader*>( reinterpret_cast<char*>( header ) - previousFooter->size );
            if ( ( previous->sizeAndFlags & USED_FLAG ) == 0 )
            {
                removeFreeBlock( previous );
                size += previousFooter->size;
                header = previous;
            }
        }

        header->sizeAndFlags = size;
        footer( header, size )->size = size;
        insertFreeBlock( header );
        --m_usedBlocks;
        ++m_stats.frees;
        m_stats.freedBytes += capacity;
        return true;
    }

    std::size_t usedBlocks() const
    {
        return m_usedBlocks;
    }

    std::size_t freeBlocks() const
    {
        return m_freeBlocks;
    }

    AllocatorStats stats() const
    {
        return m_stats;
    }

    std::size_t osBlockCount() const
    {
        return segmentCount();
    }

    std::size_t osBytes() const
    {
        std::size_t bytes = 0;
        for ( const Segment* segment = m_segments; segment != nullptr; segment = segment->next )
            bytes += segment->size;
        return bytes;
    }

#ifndef NDEBUG
    void dumpStat() const
    {
        assert( m_initialized && "coalescing allocator is not initialized" );
        std::cout << "  Coalescing free-list:\n";
        std::cout << "    segments: " << segmentCount() << '\n';
        std::cout << "    blocks: " << m_usedBlocks << " used, " << m_freeBlocks << " free\n";
        std::cout << "    requests: " << m_stats.requests << " (" << m_stats.requestedBytes
                  << " bytes), frees: " << m_stats.frees << " (" << m_stats.freedBytes
                  << " bytes)\n";
    }

    void dumpBlocks() const
    {
        assert( m_initialized && "coalescing allocator is not initialized" );
        for ( const Segment* segment = m_segments; segment != nullptr; segment = segment->next )
        {
            const char* cursor = reinterpret_cast<const char*>( segment ) + sizeof( Segment );
            const char* const end = reinterpret_cast<const char*>( segment ) + segment->size;
            while ( cursor < end )
            {
                const BlockHeader* const header = reinterpret_cast<const BlockHeader*>( cursor );
                const std::size_t size = header->sizeAndFlags & ~USED_FLAG;
                if ( ( header->sizeAndFlags & USED_FLAG ) != 0 )
                {
                    std::cout << "    " << static_cast<const void*>( cursor + sizeof( BlockHeader ) )
                              << ' ' << size - sizeof( BlockHeader ) - sizeof( BlockFooter )
                              << " coalescing\n";
                }
                cursor += size;
            }
        }
    }

    void dumpOsBlocks() const
    {
        assert( m_initialized && "coalescing allocator is not initialized" );
        for ( const Segment* segment = m_segments; segment != nullptr; segment = segment->next )
        {
            std::cout << "    " << static_cast<const void*>( segment ) << ' ' << segment->size
                      << " coalescing\n";
        }
    }
#endif

private:
    struct alignas( 8 ) BlockHeader
    {
        std::size_t sizeAndFlags;
    };

    struct alignas( 8 ) BlockFooter
    {
        std::size_t size;
    };

    struct alignas( 8 ) FreeLinks
    {
        BlockHeader* previous;
        BlockHeader* next;
    };

    struct alignas( 8 ) Segment
    {
        Segment* next;
        std::size_t size;
    };

    static constexpr std::size_t SEGMENT_SIZE = 256 * 1024;
    static constexpr std::size_t ALLOC_ALIGNMENT = 8;
    static constexpr std::size_t USED_FLAG = 1;
    static constexpr std::size_t MIN_BLOCK_SIZE =
        sizeof( BlockHeader ) + sizeof( FreeLinks ) + sizeof( BlockFooter );

    static FreeLinks* freeLinks( BlockHeader* header )
    {
        return reinterpret_cast<FreeLinks*>( header + 1 );
    }

    static BlockFooter* footer( BlockHeader* header, std::size_t size )
    {
        return reinterpret_cast<BlockFooter*>( reinterpret_cast<char*>( header ) + size - sizeof( BlockFooter ) );
    }

    void insertFreeBlock( BlockHeader* block )
    {
        FreeLinks* const links = freeLinks( block );
        links->previous = nullptr;
        links->next = m_freeList;
        if ( m_freeList != nullptr )
            freeLinks( m_freeList )->previous = block;
        m_freeList = block;
        ++m_freeBlocks;
    }

    void removeFreeBlock( BlockHeader* block )
    {
        FreeLinks* const links = freeLinks( block );
        if ( links->previous != nullptr )
            freeLinks( links->previous )->next = links->next;
        else
            m_freeList = links->next;
        if ( links->next != nullptr )
            freeLinks( links->next )->previous = links->previous;
        assert( m_freeBlocks > 0 );
        --m_freeBlocks;
    }

    BlockHeader* findFreeBlock( std::size_t size ) const
    {
        for ( BlockHeader* block = m_freeList; block != nullptr; block = freeLinks( block )->next )
            if ( ( block->sizeAndFlags & ~USED_FLAG ) >= size )
                return block;
        return nullptr;
    }

    bool createSegment( std::size_t required )
    {
        std::size_t size = required + sizeof( Segment );
        if ( size < SEGMENT_SIZE )
            size = SEGMENT_SIZE;
        size = os_memory::alignUp( size, os_memory::pageSize() );

        Segment* const segment = static_cast<Segment*>( os_memory::allocate( size ) );
        if ( segment == nullptr )
            return false;

        segment->next = m_segments;
        segment->size = size;
        m_segments = segment;

        const std::size_t blockSize = size - sizeof( Segment );
        BlockHeader* const block = reinterpret_cast<BlockHeader*>( segment + 1 );
        block->sizeAndFlags = blockSize;
        footer( block, blockSize )->size = blockSize;
        insertFreeBlock( block );

        return true;
    }

    Segment* findSegment( void* p ) const
    {
        const std::uintptr_t address = reinterpret_cast<std::uintptr_t>( p );
        for ( Segment* segment = m_segments; segment != nullptr; segment = segment->next )
        {
            const std::uintptr_t begin = reinterpret_cast<std::uintptr_t>( segment );
            if ( address >= begin + sizeof( Segment ) && address < begin + segment->size )
                return segment;
        }
        return nullptr;
    }

    std::size_t segmentCount() const
    {
        std::size_t count = 0;
        for ( const Segment* segment = m_segments; segment != nullptr; segment = segment->next )
            ++count;
        return count;
    }

private:
    bool m_initialized = false;
    Segment* m_segments = nullptr;
    BlockHeader* m_freeList = nullptr;
    std::size_t m_usedBlocks = 0;
    std::size_t m_freeBlocks = 0;
    AllocatorStats m_stats;
};
