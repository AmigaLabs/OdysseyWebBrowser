/*
 * Copyright (C) 2012 Adobe Systems Incorporated. All rights reserved.
 * Copyright (C) 2013-2023 Apple Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above
 *    copyright notice, this list of conditions and the following
 *    disclaimer.
 * 2. Redistributions in binary form must reproduce the above
 *    copyright notice, this list of conditions and the following
 *    disclaimer in the documentation and/or other materials
 *    provided with the distribution.
 * 
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER "AS IS" AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY,
 * OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR
 * TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
 * THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#pragma once

#include "CachedResourceHandle.h"
#include "CachedSVGDocumentClient.h"
#include "FilterRenderingMode.h"
#include "FilterResults.h"
#include "RenderLayer.h"
#include <wtf/TZoneMalloc.h>

namespace WebCore {

class CachedSVGDocument;
class Element;
class FilterOperations;
class GraphicsContextSwitcher;

class RenderLayerFilters final : private CachedSVGDocumentClient {
    WTF_MAKE_TZONE_ALLOCATED(RenderLayerFilters);
public:
    explicit RenderLayerFilters(RenderLayer&);
    virtual ~RenderLayerFilters();

    const LayoutRect& dirtySourceRect() const { return m_dirtySourceRect; }
    void expandDirtySourceRect(const LayoutRect& rect) { m_dirtySourceRect.unite(rect); }

    CSSFilter* filter() const { return m_filter.get(); }
    void clearFilter()
    {
        m_filter = nullptr;
        forgetLastResult();
    }
    
    bool hasFilterThatMovesPixels() const;
    bool hasFilterThatShouldBeRestrictedBySecurityOrigin() const;
    bool hasSourceImage() const;

    void updateReferenceFilterClients(const FilterOperations&);
    void removeReferenceFilterClients();

    void setPreferredFilterRenderingModes(OptionSet<FilterRenderingMode> preferredFilterRenderingModes)
    {
        if (m_preferredFilterRenderingModes != preferredFilterRenderingModes)
            forgetLastResult();
        m_preferredFilterRenderingModes = preferredFilterRenderingModes;
    }
    void setFilterScale(const FloatSize& filterScale)
    {
        if (m_filterScale != filterScale)
            forgetLastResult();
        m_filterScale = filterScale;
    }

    static bool isIdentity(RenderElement&);
    static IntOutsets calculateOutsets(RenderElement&, const FloatRect& targetBoundingBox);

    // Per render
    LayoutRect repaintRect() const { return m_repaintRect; }

    GraphicsContext* beginFilterEffect(RenderElement&, GraphicsContext&, const LayoutRect& filterBoxRect, const LayoutRect& dirtyRect, const LayoutRect& layerRepaintRect, const LayoutRect& clipRect);
    void applyFilterEffect(GraphicsContext& destinationContext);

    // Without compositing, whatever is repainted over (or under) a filtered layer paints the layer too.
    // As long as nothing changed inside the layer, the filter has nothing to compute again.
    bool canReuseLastResult(RenderElement&, const LayoutRect& filterBoxRect, const LayoutRect& dirtyRect) const;
    void applyLastResult(GraphicsContext& destinationContext);
    void contentsChanged()
    {
        m_canKeepResult = false; // It may come while the layer is being painted
        forgetLastResult();
    }
    void setCanKeepResult(bool canKeepResult, unsigned generation)
    {
        m_canKeepResult = canKeepResult;
        m_generation = generation;
    }

private:
    void notifyFinished(CachedResource&, const NetworkLoadMetrics&, LoadWillContinueInAnotherProcess) final;
    void resetDirtySourceRect() { m_dirtySourceRect = LayoutRect(); }
    void forgetLastResult()
    {
        m_hasLastResult = false;
        m_results.clear();
    }

    RenderLayer& m_layer;
    Vector<RefPtr<Element>> m_internalSVGReferences;
    Vector<CachedResourceHandle<CachedSVGDocument>> m_externalSVGReferences;

    LayoutRect m_targetBoundingBox;
    LayoutRect m_dirtySourceRect;
    LayoutRect m_repaintRect;

    OptionSet<FilterRenderingMode> m_preferredFilterRenderingModes { FilterRenderingMode::Software };
    FloatSize m_filterScale { 1, 1 };
    FloatRect m_filterRegion;

    LayoutRect m_filterBoxRect;
    unsigned m_generation { 0 };
    bool m_canKeepResult { false };
    bool m_hasLastResult { false };
    FilterResults m_results; // Used by m_targetSwitcher

    RefPtr<CSSFilter> m_filter;
    std::unique_ptr<GraphicsContextSwitcher> m_targetSwitcher;
};

} // namespace WebCore
