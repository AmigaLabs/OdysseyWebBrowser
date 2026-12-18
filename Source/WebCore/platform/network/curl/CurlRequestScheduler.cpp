/*
 * Copyright (C) 2013 Apple Inc.  All rights reserved.
 * Copyright (C) 2017 Sony Interactive Entertainment Inc.
 * Copyright (C) 2017 NAVER Corp.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL APPLE INC. OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE. 
 */

#include "config.h"
#include "CurlRequestScheduler.h"
#include <wtf/TZoneMallocInlines.h>
#if OS(AMIGAOS)
#include <proto/exec.h>
#if PLATFORM(MUI)
#include <unistd.h>
#endif
#endif

#if USE(CURL)

#include "CurlRequestSchedulerClient.h"

namespace WebCore {

WTF_MAKE_TZONE_ALLOCATED_IMPL(CurlRequestScheduler);

CurlRequestScheduler::CurlRequestScheduler(long maxConnects, long maxTotalConnections, long maxHostConnections)
    : m_maxConnects(maxConnects)
    , m_maxTotalConnections(maxTotalConnections)
    , m_maxHostConnections(maxHostConnections)
{
}

bool CurlRequestScheduler::add(CurlRequestSchedulerClient* client)
{
    ASSERT(isMainThread());

    if (!client)
        return false;

    startTransfer(client);
    startOrWakeUpThread();

    return true;
}

void CurlRequestScheduler::cancel(CurlRequestSchedulerClient* client)
{
    ASSERT(isMainThread());

    if (!client)
        return;

    cancelTransfer(client);
}

void CurlRequestScheduler::callOnWorkerThread(Function<void()>&& task)
{
    {
        Locker locker { m_mutex };
        m_taskQueue.append(WTFMove(task));
    }

    startOrWakeUpThread();
}

void CurlRequestScheduler::setMaxTotalConnections(long maxTotalConnections)
{
    {
        Locker locker { m_mutex };
        if (m_maxTotalConnections == maxTotalConnections)
            return;
        m_maxTotalConnections = maxTotalConnections;
        // The multi handle belongs to the worker thread: change it there, not while requests run.
        m_taskQueue.append([this, maxTotalConnections] {
            if (m_curlMultiHandle)
                m_curlMultiHandle->setMaxTotalConnections(maxTotalConnections);
        });
    }
    startOrWakeUpThread();
}

void CurlRequestScheduler::startOrWakeUpThread()
{
    ASSERT(isMainThread());

    {
        Locker locker { m_mutex };
        if (m_runThread) {
            wakeUpThreadIfPossible();
            return;
        }
    }

#if OS(MORPHOS)
	if (m_stopped)
		return;
#endif

    if (m_thread)
        m_thread->waitForCompletion();

    {
        Locker locker { m_mutex };
        m_runThread = true;
    }

    m_thread = Thread::create("curlThread"_s, [this] {
        workerThread();
    }, ThreadType::Network);
}

void CurlRequestScheduler::wakeUpThreadIfPossible()
{
    Locker locker { m_multiHandleMutex };
    if (!m_curlMultiHandle)
        return;

    m_curlMultiHandle->wakeUp();
}

void CurlRequestScheduler::stopThreadIfNoMoreJobRunning()
{
    ASSERT(!isMainThread());
#if !OS(MORPHOS)
    Locker locker { m_mutex };
    if (m_activeJobs.size() || m_taskQueue.size())
        return;

    m_runThread = false;
#endif
}

#if OS(MORPHOS) || OS(AMIGAOS)
void CurlRequestScheduler::stopCurlThread()
{
	m_stopped = true;
	stopThread();
}
#endif

void CurlRequestScheduler::stopThread()
{
    {
        Locker locker { m_mutex };
        m_runThread = false;
    }

    if (m_thread) {
        wakeUpThreadIfPossible();
        m_thread->waitForCompletion();
        m_thread = nullptr;
    }
}

void CurlRequestScheduler::executeTasks()
{
    ASSERT(!isMainThread());

    Vector<Function<void()>> taskQueue;

    {
        Locker locker { m_mutex };
        taskQueue = WTFMove(m_taskQueue);
    }

    for (auto& task : taskQueue)
        task();
}

#if PLATFORM(MUI) && defined(__ARIAOS4__)
// See retryConnectIfLost().
static constexpr long connectAttemptTimeoutMS = 3000;
static constexpr unsigned maxConnectAttempts = 3;
#endif

void CurlRequestScheduler::workerThread()
{
    ASSERT(!isMainThread());

    {
        Locker locker { m_multiHandleMutex };
        m_curlMultiHandle.emplace();
        m_curlMultiHandle->setMaxConnects(m_maxConnects);
        m_curlMultiHandle->setMaxTotalConnections(m_maxTotalConnections);
        m_curlMultiHandle->setMaxHostConnections(m_maxHostConnections);
    }

    while (true) {
        {
            Locker locker { m_mutex };
            if (!m_runThread)
                break;
        }

        executeTasks();

#if 1
        CURLMcode mc = CURLM_OK;
#if PLATFORM(MUI) && defined(__ARIAOS4__)
        // Wait for a socket to be ready, at most 5 ms: data that arrives is
        // handled at once instead of at the next 10 ms tick, and a transfer
        // added meanwhile (which cannot wake the poll: there is no socketpair
        // for curl_multi_wakeup) still starts within 5 ms.
        mc = m_curlMultiHandle->poll({ }, 5);
        if (mc != CURLM_OK)
            usleep(5 * 1000);
#elif PLATFORM(MUI)
        // curl_multi_poll() is unreliable on MUI and can stall request completion (and spin the CPU).
        // Use a fixed 10 ms tick instead (as in 2.34).
        usleep(10 * 1000);
#else
        const int selectTimeoutMS = 500;
        mc = m_curlMultiHandle->poll({ }, selectTimeoutMS);
        if (mc != CURLM_OK && mc != CURLM_UNRECOVERABLE_POLL) {
            break;
        }
#endif
        int activeCount = 0;
        mc = m_curlMultiHandle->perform(activeCount);
        if (mc != CURLM_OK) {
            break;
        }
#else
        int activeCount = 0;
        CURLMcode mc = m_curlMultiHandle->perform(activeCount);
        if (mc != CURLM_OK)
            break;

        const int selectTimeoutMS = 100;
        mc = m_curlMultiHandle->poll({ }, selectTimeoutMS);
        if (mc != CURLM_OK)
            break;
#endif
        // check the curl messages indicating completed transfers
        // and free their resources
        while (true) {
            int messagesInQueue = 0;
            CURLMsg* msg = m_curlMultiHandle->readInfo(messagesInQueue);
            if (!msg)
                break;

            ASSERT(msg->msg == CURLMSG_DONE);
#if PLATFORM(MUI) && defined(__ARIAOS4__)
            if (retryConnectIfLost(msg->easy_handle, msg->data.result))
                continue;
            m_connectAttempts.remove(msg->easy_handle);
#endif
            if (auto client = m_clientMaps.inlineGet(msg->easy_handle))
                completeTransfer(client, msg->data.result);
        }

        stopThreadIfNoMoreJobRunning();
    }

    {
        Locker locker { m_multiHandleMutex };
        m_curlMultiHandle.reset();
        m_runThread = false;
    }
}

void CurlRequestScheduler::startTransfer(CurlRequestSchedulerClient* client)
{
    client->retain();

    auto task = [this, client]() {
        CURL* handle = client->setupTransfer();
        if (!handle) {
            completeTransfer(client, CURLE_FAILED_INIT);
            return;
        }

#if PLATFORM(MUI) && defined(__ARIAOS4__)
        curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS, connectAttemptTimeoutMS);
        m_connectAttempts.set(handle, 1);
#endif
        auto addResult = m_curlMultiHandle->addHandle(handle);
        if (addResult != CURLM_OK) {
            completeTransfer(client, CURLE_FAILED_INIT);
            return;
        }

        ASSERT(!m_clientMaps.contains(handle));
        m_clientMaps.set(handle, client);
    };

    Locker locker { m_mutex };
    m_activeJobs.add(client);
    m_taskQueue.append(WTFMove(task));
}

#if PLATFORM(MUI) && defined(__ARIAOS4__)
// A connection whose SYN goes unanswered: now and then a router or a
// server drops every packet of one particular connection, and only a new
// connection - another local port - gets through. Browsers hide this by
// opening a second connection when the first is slow to come up; a
// request here waited instead, until the page's own timeout gave up on it
// (fast.com: 9 s, then it threw the measurement away). So the first two
// attempts get a short connect timeout, and a transfer whose connection
// did not come up in time is started again on a new connection; the last
// attempt has the normal timeout. Nothing has been sent at that point, so
// starting over is invisible to the request.

bool CurlRequestScheduler::retryConnectIfLost(CURL* handle, CURLcode result)
{
    if (result != CURLE_OPERATION_TIMEDOUT && result != CURLE_COULDNT_CONNECT)
        return false;
    auto it = m_connectAttempts.find(handle);
    if (it == m_connectAttempts.end() || it->value >= maxConnectAttempts)
        return false;
    // Only while nothing has gone out: the connect timeout covers name
    // lookup, TCP and TLS, and a request already sent is not repeated.
    long requestSize = 0;
    if (curl_easy_getinfo(handle, CURLINFO_REQUEST_SIZE, &requestSize) != CURLE_OK || requestSize > 0)
        return false;
    auto client = m_clientMaps.inlineGet(handle);
    if (!client)
        return false;

    unsigned attempt = ++it->value;
    m_curlMultiHandle->removeHandle(handle);
    if (attempt >= maxConnectAttempts)
        curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(CurlContext::singleton().connectTimeout().milliseconds()));
    if (m_curlMultiHandle->addHandle(handle) != CURLM_OK) {
        m_connectAttempts.remove(handle);
        completeTransfer(client, result);
        return true;
    }
    return true;
}
#endif

void CurlRequestScheduler::completeTransfer(CurlRequestSchedulerClient* client, CURLcode result)
{
    finalizeTransfer(client, [client, result]() {
        client->didCompleteTransfer(result);
    });
}

void CurlRequestScheduler::cancelTransfer(CurlRequestSchedulerClient* client)
{
    finalizeTransfer(client, [client]() {
        client->didCancelTransfer();
    });
}

void CurlRequestScheduler::finalizeTransfer(CurlRequestSchedulerClient* client, Function<void()> completionHandler)
{
    Locker locker { m_mutex };

    if (!m_activeJobs.contains(client)) {
        return;
    }

    m_activeJobs.remove(client);

    auto task = [this, client, completionHandler = WTFMove(completionHandler)]() {
        if (client->handle()) {
            if (m_clientMaps.contains(client->handle())) {
#if PLATFORM(MUI) && defined(__ARIAOS4__)
                m_connectAttempts.remove(client->handle());
#endif
                m_clientMaps.remove(client->handle());
                m_curlMultiHandle->removeHandle(client->handle());
            }
        }

        completionHandler();

        callOnMainThread([client]() {
            client->release();
        });
    };

    m_taskQueue.append(WTFMove(task));
}

}

#endif
