//
// Created by volt on 2025-02-17.
//




#ifndef LPG_ENGINE_SRC_LPG_CORE_ASSETS_HPP_
#define LPG_ENGINE_SRC_LPG_CORE_ASSETS_HPP_

#include <string>
#include <thread>

#include <cstddef>
#include <cstdint>

namespace lpg {



    enum class AssetType {
        Texture,
        Model,
        Material,
        Shader,
        SFX,
        Music,
        Script,
        Font,
        Blob
    };

    template<AssetType TPAssetType>
    struct AssetPath {
        static constexpr AssetType Type = TPAssetType;
        std::string path;
    };


    enum class AssetState {

        /* Asset is not loaded. */
        Offline,

        /* Asset is loaded in some intermediate form, eg in RAM as opposed to GPU. */
        Standby,

        /* Asset is fully loaded and ready for use. */
        Online
    };

    class Asset {
    public:
        virtual ~Asset() = default;
        virtual bool load() = 0;
        virtual bool unload() = 0;

        virtual size_t approxMemUsage() = 0;
        virtual size_t approxVidMemUsage() = 0;
    };


    class TextureAsset: public Asset {
        AssetPath<AssetType::Texture> source;
        intptr_t nativeHandle{};
    };

    class ModelAsset: public Asset {

    };

    class MaterialAsset: public Asset {

    };

    class ShaderAsset: public Asset {

    };

    class SFXAsset: public Asset {

    };

    class MusicAsset: public Asset {

    };

    class ScriptAsset: public Asset {

    };

    class FontAsset: public Asset {

    };

    class BlobAsset: public Asset {

    };
}


#endif //LPG_ENGINE_SRC_LPG_CORE_ASSETS_HPP_
