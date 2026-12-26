#include "GeometryArena.h"

#include <algorithm>

#include "NoxCore/Core/Log.h"

namespace Nox
{
    void GeometryArena::Init(nri::Device& device, uint32_t elementSize, uint32_t initialCapacity, uint32_t maxCapacity,
                             nri::BufferUsage usage)
    {
        m_device = &device;
        m_elementSize = elementSize;
        m_usage = usage;
        m_maxCapacity = std::max(maxCapacity, initialCapacity);
        m_capacity = initialCapacity;
        m_usedElements = 0;
        m_pageSize = 0;
        m_pageUse.clear();
        m_committedPages = 0;
        m_idleLimit = m_idlePages = 0;
        m_idleSince.clear();
        m_idleQueue.clear();

        // Sparse: the whole element space as address space (as much of it as one buffer may reserve), memory bound as ranges need it.
        if (device.supportsSparseBuffers())
        {
            const uint64_t reservable = device.getSparseBufferReserveLimit() / elementSize;
            const uint32_t reserved = static_cast<uint32_t>(std::min<uint64_t>(m_maxCapacity, reservable));
            if (reserved >= initialCapacity)
            {
                nri::Buffer buffer = createBuffer(reserved, true);
                if (buffer && buffer.getSparsePageSize() != 0)
                {
                    m_buffer = std::move(buffer);
                    m_maxCapacity = reserved;
                    m_capacity = reserved;
                    m_pageSize = m_buffer.getSparsePageSize();
                    m_pageUse.assign((uint64_t(reserved) * elementSize + m_pageSize - 1) / m_pageSize, 0);
                    m_idleSince.assign(m_pageUse.size(), 0);
                    m_allocator.emplace(m_maxCapacity);
                    return;
                }
            }
        }

        m_allocator.emplace(m_maxCapacity);
        m_buffer = createBuffer(m_capacity, false);
    }

    bool GeometryArena::changePageUse(uint32_t offset, uint32_t count, bool add)
    {
        const uint64_t firstPage = uint64_t(offset) * m_elementSize / m_pageSize;
        const uint64_t lastPage = (uint64_t(offset + count) * m_elementSize - 1) / m_pageSize;
        // The pages whose use starts (or ends), as runs.
        m_pageScratch.clear();
        for (uint64_t page = firstPage; page <= lastPage; ++page)
        {
            if (m_pageUse[page] != (add ? 0u : 1u))
                continue;
            if (add ? m_idleSince[page] != 0 : m_idleLimit > 0)
                continue; // (has its memory still, or keeps it: below)
            if (!m_pageScratch.empty() && m_pageScratch.back().firstPage + m_pageScratch.back().pageCount == page)
                ++m_pageScratch.back().pageCount;
            else
                m_pageScratch.push_back({ page, 1 });
        }
        if (!m_pageScratch.empty())
        {
            const std::span<const nri::SparsePageRange> changed(m_pageScratch);
            if (!m_device->updateSparseBuffer(m_buffer, add ? changed : std::span<const nri::SparsePageRange>{},
                                              add ? std::span<const nri::SparsePageRange>{} : changed))
            {
                // (Out of memory: once more without the idle pages', some of which may be this range's.)
                return add && m_idlePages > 0 && releaseIdlePages(0) && changePageUse(offset, count, add);
            }
        }
        for (uint64_t page = firstPage; page <= lastPage; ++page)
        {
            if (add && m_pageUse[page] == 0 && m_idleSince[page] != 0)
            {
                m_idleSince[page] = 0;
                --m_idlePages;
            }
            m_pageUse[page] = add ? m_pageUse[page] + 1 : m_pageUse[page] - 1;
            if (!add && m_pageUse[page] == 0 && m_idleLimit > 0)
            {
                if (++m_idleCounter == 0)
                    m_idleCounter = 1;
                m_idleSince[page] = m_idleCounter;
                m_idleQueue.emplace_back(page, m_idleCounter);
                ++m_idlePages;
            }
        }
        uint64_t changedPages = 0;
        for (const nri::SparsePageRange& range : m_pageScratch)
            changedPages += range.pageCount;
        m_committedPages = add ? m_committedPages + changedPages : m_committedPages - std::min(m_committedPages, changedPages);
        if (!add && m_idlePages > m_idleLimit)
            releaseIdlePages(m_idleLimit);
        return true;
    }

    bool GeometryArena::releaseIdlePages(uint64_t keep)
    {
        std::vector<nri::SparsePageRange> released;
        while (m_idlePages > keep && !m_idleQueue.empty())
        {
            const auto [page, since] = m_idleQueue.front();
            m_idleQueue.pop_front();
            if (m_idleSince[page] != since)
                continue; // (used again meanwhile)
            m_idleSince[page] = 0;
            --m_idlePages;
            released.push_back({ page, 1 });
        }
        if (released.empty())
            return true;
        m_committedPages -= std::min<uint64_t>(m_committedPages, released.size());
        return m_device->updateSparseBuffer(m_buffer, {}, released);
    }

    void GeometryArena::SetIdleBytes(uint64_t bytes)
    {
        const uint64_t limit = IsSparse() ? bytes / m_pageSize : 0;
        if (limit == m_idleLimit)
            return;
        m_idleLimit = limit;
        if (m_idlePages > limit)
            releaseIdlePages(limit);
    }

    GeometryRange GeometryArena::Allocate(uint32_t count, nri::Buffer& outGrownFrom)
    {
        if (count == 0)
            return {};

        const OffsetAllocator::Allocation allocation = m_allocator->allocate(count);
        if (allocation.offset == OffsetAllocator::Allocation::NO_SPACE)
        {
            NOX_CORE_ERROR("GeometryArena::Allocate out of space for {} elements of {} bytes", count, m_elementSize);
            return {};
        }

        if (IsSparse())
        {
            // Memory for the pages it touches that no live range had (bound before any later submission uses them).
            if (!changePageUse(allocation.offset, count, true))
            {
                NOX_CORE_ERROR("GeometryArena::Allocate out of device memory for {} elements of {} bytes", count, m_elementSize);
                m_allocator->free(allocation);
                return {};
            }
            m_usedElements += count;
            return { allocation.offset, count, allocation.metadata };
        }

        const uint32_t end = allocation.offset + count;
        if (end > m_capacity)
        {
            const uint32_t capacity = std::min(std::max(m_capacity * 2, end), m_maxCapacity);
            nri::Buffer grown = createBuffer(capacity, false);

            outGrownFrom = std::move(m_buffer);
            m_buffer = std::move(grown);
            m_capacity = capacity;
        }

        m_usedElements += count;
        return { allocation.offset, count, allocation.metadata };
    }

    void GeometryArena::Free(const GeometryRange& range)
    {
        if (!range.IsValid() || range.node == OffsetAllocator::Allocation::NO_SPACE)
            return;

        // Freeing a range twice, or one this stream never handed out, would corrupt the allocator's nodes and only show
        // up as a wild write much later.
        if (range.offset + range.count > m_capacity || range.count > m_usedElements)
        {
            NOX_CORE_ERROR("GeometryArena::Free rejected range offset {} count {} (capacity {}, used {})", range.offset,
                           range.count, m_capacity, m_usedElements);
            return;
        }

        m_allocator->free(OffsetAllocator::Allocation{ range.offset, range.node });
        m_usedElements -= range.count;
        // Pages no live range touches any more give their memory back (nothing on the GPU uses a freed range).
        if (IsSparse())
            changePageUse(range.offset, range.count, false);
    }

    bool GeometryArena::Reserve(uint32_t offset, uint32_t count, nri::Buffer& outGrownFrom)
    {
        if (count == 0)
            return true;
        if (uint64_t(offset) + count > m_maxCapacity)
            return false;
        if (IsSparse())
        {
            if (!changePageUse(offset, count, true))
                return false;
        }
        else if (offset + count > m_capacity)
        {
            const uint32_t capacity = std::min(std::max(m_capacity * 2, offset + count), m_maxCapacity);
            nri::Buffer grown = createBuffer(capacity, false);
            outGrownFrom = std::move(m_buffer);
            m_buffer = std::move(grown);
            m_capacity = capacity;
        }
        m_usedElements += count;
        return true;
    }

    void GeometryArena::Unreserve(uint32_t offset, uint32_t count)
    {
        if (count == 0 || count > m_usedElements)
            return;
        m_usedElements -= count;
        if (IsSparse())
            changePageUse(offset, count, false);
    }

    nri::Buffer GeometryArena::createBuffer(uint32_t capacity, bool sparse) const
    {
        return m_device->createBuffer(nri::BufferDesc{
            .size = uint64_t(capacity) * m_elementSize,
            .usage = m_usage,
            .sharedAcrossQueues = true, // new ranges are copied on the transfer queue while graphics reads the others
            .sparse = sparse
        });
    }
}
