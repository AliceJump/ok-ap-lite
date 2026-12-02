#pragma once

#include "collection_options.h"
#include "../components/catalog.h"
#include <vector>

namespace lite::collection {
inline std::vector<components::PackId> textPacks(CollectionLanguage language,bool requireRegex) {
    using P=components::PackId;
    std::vector<P> packs{P::ocrCore,language==CollectionLanguage::koKR?P::ocrKo:P::ocrMain};
    if(requireRegex)packs.push_back(P::ocrRegex);
    return packs;
}
inline std::vector<components::PackId> missingTextPacks(CollectionLanguage language,bool requireRegex) {
    std::vector<components::PackId> missing;
    for(auto id:textPacks(language,requireRegex))if(!components::installed(id))missing.push_back(id);
    return missing;
}
inline bool nameProtectionRequested(const CollectionOptions& o) {
    return (o.pickup && (o.filterNames || !o.pickupBlacklist.empty())) ||
           (o.mining && !o.miningBlacklist.empty()) || (o.logging && !o.loggingBlacklist.empty());
}
} // namespace lite::collection
