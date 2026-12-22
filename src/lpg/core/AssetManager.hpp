//
// Created by volt on 12/23/2024.
//

#ifndef LPG_ENGINE_ASSETMANAGER_HPP
#define LPG_ENGINE_ASSETMANAGER_HPP

#include <memory>
#include <vector>

namespace lpg {


    class AssetManager {
    public:

    private:
        std::vector<std::unique_ptr<Asset>> assets;
    };


}



#endif //LPG_ENGINE_ASSETMANAGER_HPP
