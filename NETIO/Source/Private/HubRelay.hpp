#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace netio_hub
{
    struct RelayMessage
    {
        uint64_t sequence = 0;
        std::string target;
        std::string payload;
        int64_t expiresAtMs = 0;
        size_t bytes = 0;
    };

    struct RelayStats
    {
        size_t targetQueues = 0;
        size_t pendingMessages = 0;
        size_t pendingBytes = 0;
        uint64_t accepted = 0;
        uint64_t delivered = 0;
        uint64_t expired = 0;
        uint64_t rejectedBackpressure = 0;
        uint64_t duplicateDrops = 0;
    };

    class HubRelay
    {
    public:
        HubRelay(size_t maxQueues = 64, size_t maxMessagesPerQueue = 256,
                 size_t maxBytesPerQueue = 4 * 1024 * 1024, size_t maxTotalBytes = 16 * 1024 * 1024)
            : maxQueues_(maxQueues), maxMessagesPerQueue_(maxMessagesPerQueue),
              maxBytesPerQueue_(maxBytesPerQueue), maxTotalBytes_(maxTotalBytes) {}

        bool Enqueue(const std::string& target, const std::string& payload,
                     int64_t nowMs, int64_t ttlMs, const std::string& idempotencyKey = {})
        {
            if (target.empty() || payload.empty() || ttlMs <= 0) return false;
            std::lock_guard<std::mutex> lock(mutex_);
            PurgeExpiredLocked(nowMs);

            if (!idempotencyKey.empty())
            {
                const auto [it, inserted] = seenKeys_.insert(idempotencyKey);
                if (!inserted)
                {
                    ++stats_.duplicateDrops;
                    return false;
                }
            }

            auto queueIt = queues_.find(target);
            if (queueIt == queues_.end())
            {
                if (queues_.size() >= maxQueues_)
                {
                    ++stats_.rejectedBackpressure;
                    return false;
                }
                queueIt = queues_.emplace(target, std::deque<RelayMessage>()).first;
            }

            auto& queue = queueIt->second;
            const size_t bytes = payload.size();
            if (queue.size() >= maxMessagesPerQueue_ || queueBytes_[target] + bytes > maxBytesPerQueue_ ||
                totalBytes_ + bytes > maxTotalBytes_)
            {
                ++stats_.rejectedBackpressure;
                return false;
            }

            RelayMessage message;
            message.sequence = ++nextSequence_;
            message.target = target;
            message.payload = payload;
            message.expiresAtMs = nowMs + ttlMs;
            message.bytes = bytes;
            queue.push_back(std::move(message));
            queueBytes_[target] += bytes;
            totalBytes_ += bytes;
            ++stats_.accepted;
            return true;
        }

        std::vector<RelayMessage> DrainReady(int64_t nowMs, size_t maxMessages = 128)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            PurgeExpiredLocked(nowMs);
            std::vector<RelayMessage> ready;
            ready.reserve(std::min(maxMessages, stats_.pendingMessages));
            while (ready.size() < maxMessages)
            {
                auto best = queues_.end();
                for (auto it = queues_.begin(); it != queues_.end(); ++it)
                {
                    if (!it->second.empty() && (best == queues_.end() || it->second.front().sequence < best->second.front().sequence))
                        best = it;
                }
                if (best == queues_.end()) break;
                RelayMessage message = std::move(best->second.front());
                best->second.pop_front();
                queueBytes_[message.target] -= message.bytes;
                totalBytes_ -= message.bytes;
                ++stats_.delivered;
                ready.push_back(std::move(message));
                if (best->second.empty())
                {
                    queueBytes_.erase(best->first);
                    queues_.erase(best);
                }
            }
            return ready;
        }

        void PurgeExpired(int64_t nowMs)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            PurgeExpiredLocked(nowMs);
        }

        RelayStats Stats() const
        {
            std::lock_guard<std::mutex> lock(mutex_);
            RelayStats copy = stats_;
            for (const auto& item : queues_) copy.pendingMessages += item.second.size();
            copy.pendingBytes = totalBytes_;
            copy.targetQueues = queues_.size();
            return copy;
        }

    private:
        void PurgeExpiredLocked(int64_t nowMs)
        {
            for (auto it = queues_.begin(); it != queues_.end();)
            {
                auto& queue = it->second;
                while (!queue.empty() && queue.front().expiresAtMs <= nowMs)
                {
                    const auto& message = queue.front();
                    queueBytes_[it->first] -= message.bytes;
                    totalBytes_ -= message.bytes;
                    queue.pop_front();
                    ++stats_.expired;
                }
                if (queue.empty())
                {
                    queueBytes_.erase(it->first);
                    it = queues_.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        const size_t maxQueues_;
        const size_t maxMessagesPerQueue_;
        const size_t maxBytesPerQueue_;
        const size_t maxTotalBytes_;
        mutable std::mutex mutex_;
        std::unordered_map<std::string, std::deque<RelayMessage>> queues_;
        std::unordered_map<std::string, size_t> queueBytes_;
        std::unordered_set<std::string> seenKeys_;
        size_t totalBytes_ = 0;
        uint64_t nextSequence_ = 0;
        RelayStats stats_;
    };
}