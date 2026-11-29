//
// Created by Plutex on 2026-11-29.
//

#ifndef PLUSTL_THREADOWNERTOKEN_H
#define PLUSTL_THREADOWNERTOKEN_H

#include <atomic>
#include <thread>

// 1 when the pointers' thread-affinity checks are compiled in: debug builds, unless
// PLU_DISABLE_PTR_THREAD_CHECKS turns them off.
#if !defined(NDEBUG) && !defined(PLU_DISABLE_PTR_THREAD_CHECKS)
    #define PLU_PTR_THREAD_CHECKS 1
#else
    #define PLU_PTR_THREAD_CHECKS 0
#endif

// The current-token slot has to be one per thread in the whole process, and an inline
// thread_local is one per module on Windows. A program made of several shared libraries defines
// PLUSTL_EXTERNAL_OWNER_TOKEN in all of them and CurrentThreadOwnerTokenSlot in exactly one,
// which also defines PLUSTL_OWNER_TOKEN_EXPORTS. Everyone else uses the inline definition.
#if defined(PLUSTL_EXTERNAL_OWNER_TOKEN) && defined(_WIN32)
    #if defined(PLUSTL_OWNER_TOKEN_EXPORTS)
        #define PLUSTL_OWNER_TOKEN_API __declspec(dllexport)
    #else
        #define PLUSTL_OWNER_TOKEN_API __declspec(dllimport)
    #endif
#else
    #define PLUSTL_OWNER_TOKEN_API
#endif

namespace Plu
{
    // Names the thread that owns a group of control blocks. Blocks point at a token instead of
    // storing a thread id, so changing the owner of everything built under one ThreadCreationLock
    // is a single store to Owner.
    //
    // Each thread has an immortal default token, used by everything created outside a lock and
    // never counted. Each lock makes a token of its own, counted by the blocks that point at it
    // (plus the lock), because they may outlive the lock on any thread.
    struct ThreadOwnerToken
    {
        std::atomic<std::thread::id> Owner;
        std::atomic<int> RefCount{1};
        const bool Immortal;

        // Live counted tokens, so tests can tell that none leaked. Checks only.
        static inline std::atomic<int> sLiveCounted{0};

        ThreadOwnerToken(std::thread::id owner, bool immortal) : Owner(owner), Immortal(immortal)
        {
            if (!Immortal) sLiveCounted.fetch_add(1, std::memory_order_relaxed);
        }

        ThreadOwnerToken(const ThreadOwnerToken&) = delete;
        ThreadOwnerToken& operator=(const ThreadOwnerToken&) = delete;

        ~ThreadOwnerToken()
        {
            if (!Immortal) sLiveCounted.fetch_sub(1, std::memory_order_relaxed);
        }

        void AddRef()
        {
            if (!Immortal) RefCount.fetch_add(1, std::memory_order_relaxed);
        }

        void Release()
        {
            if (!Immortal && RefCount.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
        }
    };

    // The token new control blocks of the calling thread take. Null until the first use on the
    // thread.
#if defined(PLUSTL_EXTERNAL_OWNER_TOKEN)
    PLUSTL_OWNER_TOKEN_API ThreadOwnerToken*& CurrentThreadOwnerTokenSlot();
#else
    inline ThreadOwnerToken*& CurrentThreadOwnerTokenSlot()
    {
        thread_local ThreadOwnerToken* slot = nullptr;
        return slot;
    }
#endif

    // The calling thread's token with a reference added for the caller. Null without the checks.
    inline ThreadOwnerToken* AcquireCurrentThreadOwnerToken()
    {
#if PLU_PTR_THREAD_CHECKS
        ThreadOwnerToken*& slot = CurrentThreadOwnerTokenSlot();
        // Deliberately never freed: blocks of this thread may outlive it. A leak checker can
        // report one token per thread that has exited.
        if (!slot) slot = new ThreadOwnerToken(std::this_thread::get_id(), true);
        slot->AddRef();
        return slot;
#else
        return nullptr;
#endif
    }
}

#endif //PLUSTL_THREADOWNERTOKEN_H
