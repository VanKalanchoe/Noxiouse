#pragma once
#include <deque>
#include <memory>
#include <optional>
#include <vector>

#include <NRIHPP/NRIExtensions.hpp>
#include <offsetAllocator.hpp>

namespace Nox
{
    // A sub-allocation inside one geometry stream: the element offset the shaders index with, and the allocator node
    // that Free needs back.
    struct GeometryRange
    {
        uint32_t offset = 0;
        uint32_t count = 0;
        uint32_t node = OffsetAllocator::Allocation::NO_SPACE;

        bool IsValid() const { return count > 0; }
    };

    // One geometry stream (§5.8.2): a single device buffer sub-allocated by element count.
    //
    // With sparse buffers (decision D5, nri::Device::supportsSparseBuffers) the buffer reserves the stream's whole element space
    // as address space up front, and memory is bound to it page by page: a page is committed when the first live range touches it
    // and released when the last one is freed (ranges are freed once frames are done with them). The buffer never moves, nothing
    // is copied, and the stream holds the pages its live ranges touch.
    //
    // Without them, the allocator hands out offsets from a fixed element space (the stream's ceiling) from the start, while the
    // buffer only covers the part of that space in use: an allocation reaching past the buffer grows it by copying the old
    // contents to offset 0. An allocation's offset therefore never changes, only the buffer's device address does, which
    // is why the mesh table stores offsets and the frame constants one base address per stream.
    class GeometryArena
    {
    public:
        void Init(nri::Device& device, uint32_t elementSize, uint32_t initialCapacity, uint32_t maxCapacity,
                  nri::BufferUsage usage = NRI_BUFFER_USAGE_STORAGE_STATIC);

        // Invalid when the stream is out of space. Growing leaves the buffer it grew from in outGrownFrom: the caller
        // copies its contents into the new buffer and releases it once the frames in flight are done with it.
        GeometryRange Allocate(uint32_t count, nri::Buffer& outGrownFrom);
        void Free(const GeometryRange& range);
        // A stream that mirrors another's element ranges (the skin stream mirrors the vertex stream for skinned meshes, §5.8.2): the
        // range is the other stream's, this one only gets memory for it (sparse pages, else growth like Allocate's). False when it
        // could not.
        bool Reserve(uint32_t offset, uint32_t count, nri::Buffer& outGrownFrom);
        void Unreserve(uint32_t offset, uint32_t count);
        // Sparse: up to this many bytes of pages that lost their last range keep their memory for the next ranges (0, the default: none --
        // every page is given back at once). For land that streams while the player moves: a tile goes and another comes many times a
        // second, and each commit and release is a call into the driver that may take milliseconds.
        void SetIdleBytes(uint64_t bytes);

        nri::Buffer& GetBuffer() { return m_buffer; }
        const nri::Buffer& GetBuffer() const { return m_buffer; }
        uint64_t GetDeviceAddress() const { return m_buffer ? m_buffer.getDeviceAddress() : 0; }
        // What the stream holds in device memory: its committed pages (sparse), else its buffer.
        uint64_t GetCapacityBytes() const { return IsSparse() ? m_committedPages * m_pageSize : uint64_t(m_capacity) * m_elementSize; }
        uint64_t GetUsedBytes() const { return uint64_t(m_usedElements) * m_elementSize; }
        bool IsSparse() const { return m_pageSize != 0; }

    private:
        nri::Buffer createBuffer(uint32_t capacity, bool sparse) const;
        // Sparse: the pages [offset, offset + count) touches gain (or lose) a range; pages whose count leaves 0 are committed (those that
        // reach 0 released). False when the memory could not be committed (nothing changed then).
        bool changePageUse(uint32_t offset, uint32_t count, bool add);

        nri::Device* m_device = nullptr;
        std::optional<OffsetAllocator::Allocator> m_allocator;
        nri::Buffer m_buffer;
        nri::BufferUsage m_usage = NRI_BUFFER_USAGE_STORAGE_STATIC;
        uint32_t m_elementSize = 0;
        uint32_t m_capacity = 0;     // elements the buffer covers
        uint32_t m_maxCapacity = 0;  // elements the allocator hands out from
        uint32_t m_usedElements = 0; // elements held by live allocations
        // Sparse: bytes per page (0: not sparse), live ranges touching each page, pages with memory.
        uint64_t m_pageSize = 0;
        std::vector<uint32_t> m_pageUse;
        uint64_t m_committedPages = 0;
        std::vector<nri::SparsePageRange> m_pageScratch;
        // Pages with memory and no range (SetIdleBytes): the longest idle first; a page used again leaves by its flag, its place in the queue
        // is skipped later (m_idleSince tells an old place from its newest).
        bool releaseIdlePages(uint64_t keep);
        uint64_t m_idleLimit = 0; // pages
        uint64_t m_idlePages = 0;
        uint32_t m_idleCounter = 0;
        std::vector<uint32_t> m_idleSince; // per page; 0: not idle
        std::deque<std::pair<uint64_t, uint32_t>> m_idleQueue;
    };
}
