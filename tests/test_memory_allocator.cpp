#include "memory_allocator.hpp"

#include <cppunit/extensions/HelperMacros.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace memory_allocator_tests {

const std::size_t MiB = 1024 * 1024;

bool isAligned8(const void* pointer) {
    return reinterpret_cast<std::uintptr_t>(pointer) % 8 == 0;
}

void fillPattern(unsigned char* memory, std::size_t size, unsigned int seed) {
    for (std::size_t i = 0; i < size; ++i) {
        memory[i] = static_cast<unsigned char>(seed + i * 31u);
    }
}

void checkPattern(const unsigned char* memory, std::size_t size, unsigned int seed) {
    for (std::size_t i = 0; i < size; ++i) {
        const unsigned char expected = static_cast<unsigned char>(seed + i * 31u);
        if (memory[i] != expected) {
            CPPUNIT_FAIL("memory pattern mismatch");
        }
    }
}

std::size_t countOsBlocks(const std::string& output) {
    const std::string marker = "  OS blocks: ";
    const std::size_t position = output.find(marker);
    if (position == std::string::npos) {
        return 0;
    }

    const std::size_t lineEnd = output.find('\n', position);
    if (lineEnd == std::string::npos) {
        return 0;
    }

    std::istringstream stream(output.substr(lineEnd + 1));
    std::string line;
    std::size_t count = 0;
    while (std::getline(stream, line)) {
        if (!line.empty()) {
            ++count;
        }
    }
    return count;
}

#ifndef NDEBUG

class CoutCapture {
public:
    CoutCapture() : m_previous(std::cout.rdbuf(m_stream.rdbuf())) {
    }

    ~CoutCapture() {
        std::cout.rdbuf(m_previous);
    }

    std::string str() const {
        return m_stream.str();
    }

private:
    std::ostringstream m_stream;
    std::streambuf* m_previous;
};

#endif

class MemoryAllocatorTest : public CppUnit::TestFixture {
    CPPUNIT_TEST_SUITE(MemoryAllocatorTest);
    CPPUNIT_TEST(testTaskExample);
    CPPUNIT_TEST(testZeroSizeAndNullFree);
    CPPUNIT_TEST(testAlignment);
    CPPUNIT_TEST(testFsaSizeClassBoundaries);
    CPPUNIT_TEST(testFsaReuse);
    CPPUNIT_TEST(testFsaDistinctBlocks);
    CPPUNIT_TEST(testFsaManyBlocks);
    CPPUNIT_TEST(testFsaLargeClass);
    CPPUNIT_TEST(testCoalesceBasic);
    CPPUNIT_TEST(testCoalesceSmallBlocks);
    CPPUNIT_TEST(testCoalesceSmallBlockMerge);
    CPPUNIT_TEST(testCoalesceReuse);
    CPPUNIT_TEST(testCoalesceSplit);
    CPPUNIT_TEST(testCoalesceMergeWithNext);
    CPPUNIT_TEST(testCoalesceMergeWithPrevious);
    CPPUNIT_TEST(testCoalesceMergeBothNeighbours);
    CPPUNIT_TEST(testCoalesceMultipleSegments);
    CPPUNIT_TEST(testThresholdBoundary);
    CPPUNIT_TEST(testLargeOsAllocations);
    CPPUNIT_TEST(testMixedWorkload);
    CPPUNIT_TEST(testInitDestroyCycles);
#ifndef NDEBUG
    CPPUNIT_TEST(testDumpStat);
    CPPUNIT_TEST(testDumpBlocks);
#endif
    CPPUNIT_TEST_SUITE_END();

public:
    void testTaskExample() {
        MemoryAllocator allocator;
        allocator.init();

        int* pi = static_cast<int*>(allocator.alloc(sizeof(int)));
        double* pd = static_cast<double*>(allocator.alloc(sizeof(double)));
        int* pa = static_cast<int*>(allocator.alloc(10 * sizeof(int)));

        CPPUNIT_ASSERT(pi != nullptr);
        CPPUNIT_ASSERT(pd != nullptr);
        CPPUNIT_ASSERT(pa != nullptr);
        CPPUNIT_ASSERT(isAligned8(pi));
        CPPUNIT_ASSERT(isAligned8(pd));
        CPPUNIT_ASSERT(isAligned8(pa));

        *pi = 42;
        *pd = 2.5;
        for (int i = 0; i < 10; ++i) {
            pa[i] = i * i;
        }

#ifndef NDEBUG
        {
            CoutCapture capture;
            allocator.dumpStat();
            allocator.dumpBlocks();

            const std::string output = capture.str();
            CPPUNIT_ASSERT(output.find("MemoryAllocator statistics\n") != std::string::npos);
            CPPUNIT_ASSERT(output.find("requests: 3 (52 bytes), frees: 0 (0 bytes)") !=
                           std::string::npos);
            CPPUNIT_ASSERT(output.find("total blocks: 3 used, ") != std::string::npos);
            CPPUNIT_ASSERT(output.find("FSA:") != std::string::npos);
            CPPUNIT_ASSERT(output.find("FSA request histogram:\n") != std::string::npos);
            CPPUNIT_ASSERT(output.find("  OS blocks: 7 (") != std::string::npos);
            CPPUNIT_ASSERT(output.find("Allocated blocks: 3\n") != std::string::npos);
        }
#endif

        CPPUNIT_ASSERT_EQUAL(42, *pi);
        CPPUNIT_ASSERT_EQUAL(2.5, *pd);
        for (int i = 0; i < 10; ++i) {
            CPPUNIT_ASSERT_EQUAL(i * i, pa[i]);
        }

        allocator.free(pa);
        allocator.free(pd);
        allocator.free(pi);
        allocator.destroy();
    }

    void testZeroSizeAndNullFree() {
        MemoryAllocator allocator;
        allocator.init();

        CPPUNIT_ASSERT(allocator.alloc(0) == nullptr);
        allocator.free(nullptr);

        void* block = allocator.alloc(1);
        CPPUNIT_ASSERT(block != nullptr);
        allocator.free(block);

        allocator.destroy();
    }

    void testAlignment() {
        const std::size_t sizes[] = {
            1, 2, 3, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 65,
            127, 128, 129, 255, 256, 257, 511, 512, 513, 520,
            1000, 4096, 65535, 65536, 200000, MiB,
            10 * MiB, 10 * MiB + 1,
        };

        MemoryAllocator allocator;
        allocator.init();

        for (std::size_t size : sizes) {
            unsigned char* block = static_cast<unsigned char*>(allocator.alloc(size));
            CPPUNIT_ASSERT(block != nullptr);
            CPPUNIT_ASSERT(isAligned8(block));

            if (size >= 1) {
                block[0] = 0xA5;
            }
            if (size >= 2) {
                block[size - 1] = 0x5A;
            }
            if (size >= 3) {
                block[size / 2] = 0x3C;
            }

            if (size >= 1) {
                CPPUNIT_ASSERT(block[0] == 0xA5);
            }
            if (size >= 2) {
                CPPUNIT_ASSERT(block[size - 1] == 0x5A);
            }
            if (size >= 3) {
                CPPUNIT_ASSERT(block[size / 2] == 0x3C);
            }

            allocator.free(block);
        }

        allocator.destroy();
    }

    void testFsaSizeClassBoundaries() {
        const std::size_t sizes[] = {
            1, 8, 15, 16, 17, 23, 24, 31, 32, 33, 63, 64, 65,
            95, 127, 128, 129, 200, 255, 256, 257, 400, 511, 512,
        };

        struct Allocation {
            unsigned char* memory;
            std::size_t size;
            unsigned int seed;
        };

        MemoryAllocator allocator;
        allocator.init();

        std::vector<Allocation> allocations;
        std::set<std::uintptr_t> addresses;

        unsigned int seed = 1;
        for (std::size_t size : sizes) {
            unsigned char* memory = static_cast<unsigned char*>(allocator.alloc(size));
            CPPUNIT_ASSERT(memory != nullptr);
            CPPUNIT_ASSERT(isAligned8(memory));
            CPPUNIT_ASSERT(addresses.insert(reinterpret_cast<std::uintptr_t>(memory)).second);

            fillPattern(memory, size, seed);
            allocations.push_back(Allocation{memory, size, seed});
            ++seed;
        }

        for (const Allocation& allocation : allocations) {
            checkPattern(allocation.memory, allocation.size, allocation.seed);
        }

        for (const Allocation& allocation : allocations) {
            allocator.free(allocation.memory);
        }

        allocator.destroy();
    }

    void testFsaReuse() {
        MemoryAllocator allocator;
        allocator.init();

        void* first = allocator.alloc(16);
        void* second = allocator.alloc(16);
        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);
        CPPUNIT_ASSERT(first != second);

        allocator.free(first);
        void* reused = allocator.alloc(16);
        CPPUNIT_ASSERT(reused == first);

        allocator.free(reused);
        allocator.free(second);
        allocator.destroy();
    }

    void testFsaDistinctBlocks() {
        const std::size_t count = 256;

        MemoryAllocator allocator;
        allocator.init();

        std::vector<unsigned char*> blocks;
        blocks.reserve(count);
        std::set<std::uintptr_t> addresses;

        for (std::size_t i = 0; i < count; ++i) {
            unsigned char* block = static_cast<unsigned char*>(allocator.alloc(32));
            CPPUNIT_ASSERT(block != nullptr);
            CPPUNIT_ASSERT(isAligned8(block));
            CPPUNIT_ASSERT(addresses.insert(reinterpret_cast<std::uintptr_t>(block)).second);

            fillPattern(block, 32, static_cast<unsigned int>(i));
            blocks.push_back(block);
        }

        for (std::size_t i = 0; i < count; ++i) {
            checkPattern(blocks[i], 32, static_cast<unsigned int>(i));
        }

        for (unsigned char* block : blocks) {
            allocator.free(block);
        }

        allocator.destroy();
    }

    void testFsaManyBlocks() {
        const std::size_t count = 5000;

        MemoryAllocator allocator;
        allocator.init();

        std::vector<int*> blocks;
        blocks.reserve(count);
        std::set<std::uintptr_t> addresses;

        for (std::size_t i = 0; i < count; ++i) {
            int* block = static_cast<int*>(allocator.alloc(sizeof(int)));
            CPPUNIT_ASSERT(block != nullptr);
            CPPUNIT_ASSERT(isAligned8(block));
            CPPUNIT_ASSERT(addresses.insert(reinterpret_cast<std::uintptr_t>(block)).second);

            *block = static_cast<int>(i);
            blocks.push_back(block);
        }

        for (std::size_t i = 0; i < count; ++i) {
            CPPUNIT_ASSERT_EQUAL(static_cast<int>(i), *blocks[i]);
        }

        std::vector<std::size_t> order(count);
        for (std::size_t i = 0; i < count; ++i) {
            order[i] = i;
        }
        std::shuffle(order.begin(), order.end(), std::mt19937(12345u));

        for (std::size_t index : order) {
            allocator.free(blocks[index]);
        }

        allocator.destroy();
    }

    void testFsaLargeClass() {
        const std::size_t count = 300;

        MemoryAllocator allocator;
        allocator.init();

        std::vector<unsigned char*> blocks;
        blocks.reserve(count);
        std::set<std::uintptr_t> addresses;

        for (std::size_t i = 0; i < count; ++i) {
            unsigned char* block = static_cast<unsigned char*>(allocator.alloc(512));
            CPPUNIT_ASSERT(block != nullptr);
            CPPUNIT_ASSERT(isAligned8(block));
            CPPUNIT_ASSERT(addresses.insert(reinterpret_cast<std::uintptr_t>(block)).second);

            fillPattern(block, 512, static_cast<unsigned int>(i));
            blocks.push_back(block);
        }

        for (std::size_t i = 0; i < count; ++i) {
            checkPattern(blocks[i], 512, static_cast<unsigned int>(i));
        }

        for (unsigned char* block : blocks) {
            allocator.free(block);
        }

        allocator.destroy();
    }

    void testCoalesceBasic() {
        const std::size_t sizes[] = {
            513, 514, 520, 600, 1000, 4096, 65536, 200000, MiB,
        };

        MemoryAllocator allocator;
        allocator.init();

        unsigned int seed = 1;
        for (std::size_t size : sizes) {
            unsigned char* block = static_cast<unsigned char*>(allocator.alloc(size));
            CPPUNIT_ASSERT(block != nullptr);
            CPPUNIT_ASSERT(isAligned8(block));

            fillPattern(block, size, seed);
            checkPattern(block, size, seed);
            allocator.free(block);
            ++seed;
        }

        unsigned char* first = static_cast<unsigned char*>(allocator.alloc(1000));
        unsigned char* second = static_cast<unsigned char*>(allocator.alloc(50000));
        unsigned char* third = static_cast<unsigned char*>(allocator.alloc(300000));

        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);
        CPPUNIT_ASSERT(third != nullptr);

        fillPattern(first, 1000, 10);
        fillPattern(second, 50000, 11);
        fillPattern(third, 300000, 12);

        checkPattern(first, 1000, 10);
        checkPattern(second, 50000, 11);
        checkPattern(third, 300000, 12);

        allocator.free(second);
        allocator.free(first);
        allocator.free(third);
        allocator.destroy();
    }

    void testCoalesceSmallBlocks() {
        const std::size_t sizes[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 16, 17, 24, 31, 32, 33};

        CoalesceAllocator allocator;
        allocator.init();

        std::vector<unsigned char*> blocks;
        blocks.reserve(sizeof(sizes) / sizeof(sizes[0]));

        unsigned int seed = 1;
        for (std::size_t size : sizes) {
            unsigned char* block = static_cast<unsigned char*>(allocator.alloc(size));
            CPPUNIT_ASSERT(block != nullptr);
            CPPUNIT_ASSERT(isAligned8(block));
            fillPattern(block, size, seed);
            blocks.push_back(block);
            ++seed;
        }

        CPPUNIT_ASSERT_EQUAL(blocks.size(), allocator.usedBlocks());

        for (std::size_t i = 0; i < blocks.size(); i += 2) {
            allocator.free(blocks[i]);
        }
        for (std::size_t i = 1; i < blocks.size(); i += 2) {
            checkPattern(blocks[i], sizes[i], static_cast<unsigned int>(i + 1));
        }
        for (std::size_t i = 1; i < blocks.size(); i += 2) {
            allocator.free(blocks[i]);
        }

        CPPUNIT_ASSERT_EQUAL(std::size_t(0), allocator.usedBlocks());
        CPPUNIT_ASSERT_EQUAL(std::size_t(1), allocator.freeBlocks());
        allocator.destroy();
    }

    void testCoalesceSmallBlockMerge() {
        CoalesceAllocator allocator;
        allocator.init();

        unsigned char* blocks[4];
        for (int i = 0; i < 4; ++i) {
            blocks[i] = static_cast<unsigned char*>(allocator.alloc(1));
            CPPUNIT_ASSERT(blocks[i] != nullptr);
            CPPUNIT_ASSERT(isAligned8(blocks[i]));
            *blocks[i] = static_cast<unsigned char>(0xA0 + i);
        }
        CPPUNIT_ASSERT_EQUAL(std::size_t(4), allocator.usedBlocks());

        allocator.free(blocks[1]);
        allocator.free(blocks[2]);
        CPPUNIT_ASSERT_EQUAL(static_cast<unsigned char>(0xA0), *blocks[0]);
        CPPUNIT_ASSERT_EQUAL(static_cast<unsigned char>(0xA3), *blocks[3]);

        allocator.free(blocks[0]);
        allocator.free(blocks[3]);
        CPPUNIT_ASSERT_EQUAL(std::size_t(0), allocator.usedBlocks());
        CPPUNIT_ASSERT_EQUAL(std::size_t(1), allocator.freeBlocks());

        allocator.destroy();
    }

    void testCoalesceReuse() {
        MemoryAllocator allocator;
        allocator.init();

        void* first = allocator.alloc(1000);
        CPPUNIT_ASSERT(first != nullptr);
        allocator.free(first);

        void* second = allocator.alloc(1000);
        CPPUNIT_ASSERT(second == first);
        allocator.free(second);

        void* third = allocator.alloc(12345);
        CPPUNIT_ASSERT(third != nullptr);
        allocator.free(third);

        void* fourth = allocator.alloc(12345);
        CPPUNIT_ASSERT(fourth == third);
        allocator.free(fourth);

        allocator.destroy();
    }

    void testCoalesceSplit() {
        MemoryAllocator allocator;
        allocator.init();

        unsigned char* first = static_cast<unsigned char*>(allocator.alloc(100 * 1024));
        unsigned char* second = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);

        allocator.free(first);

        unsigned char* split = static_cast<unsigned char*>(allocator.alloc(60 * 1024));
        CPPUNIT_ASSERT(split == first);

        unsigned char* remainder = static_cast<unsigned char*>(allocator.alloc(30 * 1024));
        CPPUNIT_ASSERT(remainder == first + 60 * 1024 + 16);

        fillPattern(split, 60 * 1024, 21);
        fillPattern(remainder, 30 * 1024, 22);
        checkPattern(split, 60 * 1024, 21);
        checkPattern(remainder, 30 * 1024, 22);

        allocator.free(remainder);
        allocator.free(split);
        allocator.free(second);
        allocator.destroy();
    }

    void testCoalesceMergeWithNext() {
        MemoryAllocator allocator;
        allocator.init();

        unsigned char* first = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        unsigned char* second = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        unsigned char* third = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);
        CPPUNIT_ASSERT(third != nullptr);

        fillPattern(first, 40 * 1024, 31);
        fillPattern(second, 40 * 1024, 32);
        fillPattern(third, 40 * 1024, 33);

        allocator.free(second);
        allocator.free(first);

        unsigned char* merged = static_cast<unsigned char*>(allocator.alloc(80 * 1024));
        CPPUNIT_ASSERT(merged == first);

        fillPattern(merged, 80 * 1024, 34);
        checkPattern(merged, 80 * 1024, 34);

        allocator.free(merged);
        allocator.free(third);
        allocator.destroy();
    }

    void testCoalesceMergeWithPrevious() {
        MemoryAllocator allocator;
        allocator.init();

        unsigned char* first = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        unsigned char* second = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        unsigned char* third = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);
        CPPUNIT_ASSERT(third != nullptr);

        fillPattern(first, 40 * 1024, 41);
        fillPattern(second, 40 * 1024, 42);
        fillPattern(third, 40 * 1024, 43);

        allocator.free(first);
        allocator.free(second);

        unsigned char* merged = static_cast<unsigned char*>(allocator.alloc(80 * 1024));
        CPPUNIT_ASSERT(merged == first);

        fillPattern(merged, 80 * 1024, 44);
        checkPattern(merged, 80 * 1024, 44);

        allocator.free(merged);
        allocator.free(third);
        allocator.destroy();
    }

    void testCoalesceMergeBothNeighbours() {
        MemoryAllocator allocator;
        allocator.init();

        unsigned char* first = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        unsigned char* second = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        unsigned char* third = static_cast<unsigned char*>(allocator.alloc(40 * 1024));
        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);
        CPPUNIT_ASSERT(third != nullptr);

        fillPattern(first, 40 * 1024, 45);
        fillPattern(second, 40 * 1024, 46);
        fillPattern(third, 40 * 1024, 47);

        allocator.free(second);
        allocator.free(first);
        allocator.free(third);

        unsigned char* merged = static_cast<unsigned char*>(allocator.alloc(120 * 1024));
        CPPUNIT_ASSERT(merged == first);

        fillPattern(merged, 120 * 1024, 48);
        checkPattern(merged, 120 * 1024, 48);

        allocator.free(merged);
        allocator.destroy();
    }

    void testCoalesceMultipleSegments() {
        const std::size_t count = 10;
        const std::size_t blockSize = 200 * 1024;

        MemoryAllocator allocator;
        allocator.init();

        std::vector<unsigned char*> blocks;
        blocks.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            unsigned char* block = static_cast<unsigned char*>(allocator.alloc(blockSize));
            CPPUNIT_ASSERT(block != nullptr);
            CPPUNIT_ASSERT(isAligned8(block));
            fillPattern(block, blockSize, static_cast<unsigned int>(i));
            blocks.push_back(block);
        }

        for (std::size_t i = 0; i < count; i += 2) {
            allocator.free(blocks[i]);
        }
        for (std::size_t i = 1; i < count; i += 2) {
            checkPattern(blocks[i], blockSize, static_cast<unsigned int>(i));
        }

        for (std::size_t i = 1; i < count; i += 2) {
            allocator.free(blocks[i]);
        }

        unsigned char* reused = static_cast<unsigned char*>(allocator.alloc(blockSize));
        CPPUNIT_ASSERT(reused == blocks[count - 1]);

        fillPattern(reused, blockSize, 55);
        checkPattern(reused, blockSize, 55);
        allocator.free(reused);

        allocator.destroy();
    }

    void testThresholdBoundary() {
        MemoryAllocator allocator;
        allocator.init();

        unsigned char* exact = static_cast<unsigned char*>(allocator.alloc(10 * MiB));
        CPPUNIT_ASSERT(exact != nullptr);
        CPPUNIT_ASSERT(isAligned8(exact));
        exact[0] = 0x11;
        exact[10 * MiB - 1] = 0x22;
        CPPUNIT_ASSERT(exact[0] == 0x11);
        CPPUNIT_ASSERT(exact[10 * MiB - 1] == 0x22);
        allocator.free(exact);

        unsigned char* over = static_cast<unsigned char*>(allocator.alloc(10 * MiB + 1));
        CPPUNIT_ASSERT(over != nullptr);
        CPPUNIT_ASSERT(isAligned8(over));
        over[0] = 0x33;
        over[10 * MiB] = 0x44;
        CPPUNIT_ASSERT(over[0] == 0x33);
        CPPUNIT_ASSERT(over[10 * MiB] == 0x44);

#ifndef NDEBUG
        {
            CoutCapture capture;
            allocator.dumpStat();
            const std::string output = capture.str();
            CPPUNIT_ASSERT(output.find("requests: 2 (") != std::string::npos);
            CPPUNIT_ASSERT(output.find("total blocks: 1 used, ") != std::string::npos);
            CPPUNIT_ASSERT(output.find("Large OS blocks (> 10 MiB):\n    blocks: 1 (") !=
                           std::string::npos);
            CPPUNIT_ASSERT_EQUAL(std::size_t(9), countOsBlocks(output));
        }
#endif

        allocator.free(over);
        allocator.destroy();
    }

    void testLargeOsAllocations() {
        const std::size_t firstSize = 10 * MiB + 1;
        const std::size_t secondSize = 12 * MiB + 333;

        MemoryAllocator allocator;
        allocator.init();

        unsigned char* first = static_cast<unsigned char*>(allocator.alloc(firstSize));
        unsigned char* second = static_cast<unsigned char*>(allocator.alloc(secondSize));
        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);
        CPPUNIT_ASSERT(isAligned8(first));
        CPPUNIT_ASSERT(isAligned8(second));

        fillPattern(first, firstSize, 61);
        fillPattern(second, secondSize, 62);

        checkPattern(first, firstSize, 61);
        checkPattern(second, secondSize, 62);

        allocator.free(second);
        checkPattern(first, firstSize, 61);

        allocator.free(first);
        allocator.destroy();
    }

    void testMixedWorkload() {
        struct Allocation {
            unsigned char* memory;
            std::size_t size;
            unsigned int seed;
        };

        const int steps = 4000;
        const std::size_t maxLive = 400;

        MemoryAllocator allocator;
        allocator.init();

        std::mt19937 generator(0xC0FFEEu);
        std::vector<Allocation> live;
        std::size_t largeLive = 0;
        unsigned int seed = 1;

        for (int step = 0; step < steps; ++step) {
            const bool wantAllocate =
                live.empty() || (generator() % 100 < 60 && live.size() < maxLive);

            if (wantAllocate) {
                const unsigned int pick = generator() % 100;
                std::size_t size;
                if (pick < 65) {
                    size = 1 + generator() % 512;
                } else if (pick < 95 || largeLive >= 2) {
                    size = 513 + generator() % (256 * 1024);
                } else {
                    size = 10 * MiB + 1 + generator() % 4096;
                    ++largeLive;
                }

                unsigned char* memory = static_cast<unsigned char*>(allocator.alloc(size));
                CPPUNIT_ASSERT(memory != nullptr);
                CPPUNIT_ASSERT(isAligned8(memory));

                fillPattern(memory, size, seed);
                live.push_back(Allocation{memory, size, seed});
                ++seed;
            } else {
                const std::size_t index = generator() % live.size();
                Allocation allocation = live[index];

                checkPattern(allocation.memory, allocation.size, allocation.seed);
                if (allocation.size > 10 * MiB) {
                    --largeLive;
                }

                allocator.free(allocation.memory);
                live[index] = live.back();
                live.pop_back();
            }
        }

        for (const Allocation& allocation : live) {
            checkPattern(allocation.memory, allocation.size, allocation.seed);
            allocator.free(allocation.memory);
        }

        allocator.destroy();
    }

    void testInitDestroyCycles() {
        MemoryAllocator allocator;

        allocator.init();
        void* first = allocator.alloc(100);
        CPPUNIT_ASSERT(first != nullptr);
        allocator.free(first);
        allocator.destroy();

        allocator.init();
        void* second = allocator.alloc(1000);
        CPPUNIT_ASSERT(second != nullptr);
        unsigned char* memory = static_cast<unsigned char*>(second);
        fillPattern(memory, 1000, 71);
        checkPattern(memory, 1000, 71);
        allocator.free(second);
        allocator.destroy();
    }

#ifndef NDEBUG

    void testDumpStat() {
        MemoryAllocator allocator;
        allocator.init();

        void* first = allocator.alloc(16);
        void* second = allocator.alloc(40);
        void* third = allocator.alloc(1000);
        void* fourth = allocator.alloc(10 * MiB + 1);

        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);
        CPPUNIT_ASSERT(third != nullptr);
        CPPUNIT_ASSERT(fourth != nullptr);

        {
            CoutCapture capture;
            allocator.dumpStat();
            const std::string output = capture.str();

            CPPUNIT_ASSERT(output.find("MemoryAllocator statistics\n") != std::string::npos);
            CPPUNIT_ASSERT(output.find("requests: 4 (10486817 bytes), frees: 0 (0 bytes)") !=
                           std::string::npos);
            CPPUNIT_ASSERT(output.find("total blocks: 4 used, ") != std::string::npos);
            CPPUNIT_ASSERT(output.find("FSA:\n") != std::string::npos);
            CPPUNIT_ASSERT(output.find("FSA request histogram:\n") != std::string::npos);
            CPPUNIT_ASSERT(output.find("Coalescing free-list:\n    segments: 1\n") !=
                           std::string::npos);
            CPPUNIT_ASSERT(output.find("    requests: 1 (1000 bytes), frees: 0 (0 bytes)\n") !=
                           std::string::npos);
            CPPUNIT_ASSERT(output.find("  Large OS blocks (> 10 MiB):\n    blocks: 1 (10485761 bytes)\n") !=
                           std::string::npos);
            CPPUNIT_ASSERT(output.find("  OS blocks: 8 (") != std::string::npos);
            CPPUNIT_ASSERT_EQUAL(std::size_t(8), countOsBlocks(output));
        }

        allocator.free(fourth);
        allocator.free(third);
        allocator.free(second);
        allocator.free(first);

        {
            CoutCapture capture;
            allocator.dumpStat();
            const std::string output = capture.str();

            CPPUNIT_ASSERT(output.find("requests: 4 (10486817 bytes), frees: 4 (") !=
                           std::string::npos);
            CPPUNIT_ASSERT(output.find("total blocks: 0 used, ") != std::string::npos);
            CPPUNIT_ASSERT(output.find("Coalescing free-list:\n    segments: 1\n"
                                       "    blocks: 0 used, 1 free\n") != std::string::npos);
            CPPUNIT_ASSERT(output.find("Large OS blocks (> 10 MiB):\n    blocks: 0 (0 bytes)\n") !=
                           std::string::npos);
            CPPUNIT_ASSERT(output.find("  OS blocks: 7 (") != std::string::npos);
            CPPUNIT_ASSERT_EQUAL(std::size_t(7), countOsBlocks(output));
        }

        allocator.destroy();
    }

    void testDumpBlocks() {
        MemoryAllocator allocator;
        allocator.init();

        void* first = allocator.alloc(16);
        void* second = allocator.alloc(1000);
        CPPUNIT_ASSERT(first != nullptr);
        CPPUNIT_ASSERT(second != nullptr);

        CoutCapture capture;
        allocator.dumpBlocks();
        const std::string output = capture.str();

        CPPUNIT_ASSERT(output.find("Allocated blocks: 2\n") != std::string::npos);

        std::ostringstream firstAddress;
        firstAddress << first;
        std::ostringstream secondAddress;
        secondAddress << second;
        CPPUNIT_ASSERT(output.find(firstAddress.str() + " 16 FSA") != std::string::npos);
        CPPUNIT_ASSERT(output.find(secondAddress.str() + " 1000 coalescing") != std::string::npos);

        allocator.free(second);
        allocator.free(first);
        allocator.destroy();
    }

#endif
};

} // namespace memory_allocator_tests

CPPUNIT_TEST_SUITE_REGISTRATION(memory_allocator_tests::MemoryAllocatorTest);
