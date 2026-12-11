#include "gfx/EmbeddedFonts.h"

#include "core/Resources.h"

#include <array>
#include <limits>
#include <string>
#include <string_view>

using Microsoft::WRL::ComPtr;

namespace ot::gfx {
namespace {

std::wstring familyName(IDWriteFontCollection* collection, std::wstring_view preferred, std::wstring_view fallbackToken) {
    UINT32 index = 0;
    BOOL exists = FALSE;
    const std::wstring preferredName(preferred);
    if (SUCCEEDED(collection->FindFamilyName(preferredName.c_str(), &index, &exists)) && exists) return preferredName;

    for (UINT32 i = 0; i < collection->GetFontFamilyCount(); ++i) {
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteLocalizedStrings> names;
        if (FAILED(collection->GetFontFamily(i, &family)) || FAILED(family->GetFamilyNames(&names)) ||
            names->GetCount() == 0) {
            continue;
        }
        UINT32 localeIndex = 0;
        BOOL localeExists = FALSE;
        if (FAILED(names->FindLocaleName(L"en-us", &localeIndex, &localeExists)) || !localeExists) localeIndex = 0;
        UINT32 length = 0;
        if (FAILED(names->GetStringLength(localeIndex, &length))) continue;
        std::wstring name(length + 1, L'\0');
        if (FAILED(names->GetString(localeIndex, name.data(), length + 1))) continue;
        name.resize(length);
        if (name.find(fallbackToken) != std::wstring::npos) return name;
    }
    return {};
}

} // namespace

EmbeddedFonts::~EmbeddedFonts() { reset(); }

void EmbeddedFonts::reset() {
    _collection.Reset();
    _interfaceFamily.clear();
    _monospaceFamily.clear();
    _files.clear();
    if (_registered && _factory && _loader) _factory->UnregisterFontFileLoader(_loader.Get());
    _registered = false;
    _loader.Reset();
    _factory3.Reset();
    _factory5.Reset();
    _factory.Reset();
}

bool EmbeddedFonts::initialize(IDWriteFactory* factory) {
    reset();
    if (!factory) return false;
    _factory = factory;
    if (FAILED(_factory.As(&_factory3)) || FAILED(_factory.As(&_factory5)) ||
        FAILED(_factory5->CreateInMemoryFontFileLoader(&_loader)) ||
        FAILED(_factory->RegisterFontFileLoader(_loader.Get()))) {
        reset();
        return false;
    }
    _registered = true;

    ComPtr<IDWriteFontSetBuilder1> builder;
    if (FAILED(_factory5->CreateFontSetBuilder(&builder))) {
        reset();
        return false;
    }

    constexpr std::array<std::wstring_view, 2> fontResources{
        L"fonts/BricolageGrotesque.ttf", L"fonts/JetBrainsMono.ttf"};
    for (const auto resourceName : fontResources) {
        const std::string_view bytes = ot::core::resources::load(resourceName);
        if (bytes.empty() || bytes.size() > std::numeric_limits<UINT32>::max()) {
            reset();
            return false;
        }
        ComPtr<IDWriteFontFile> file;
        if (FAILED(_loader->CreateInMemoryFontFileReference(_factory.Get(), bytes.data(),
                                                            static_cast<UINT32>(bytes.size()), nullptr, &file)) ||
            FAILED(builder->AddFontFile(file.Get()))) {
            reset();
            return false;
        }
        _files.push_back(std::move(file));
    }

    ComPtr<IDWriteFontSet> fontSet;
    if (FAILED(builder->CreateFontSet(&fontSet))) {
        reset();
        return false;
    }

    ComPtr<IDWriteFactory6> factory6;
    ComPtr<IDWriteFontCollection2> collection2;
    if (SUCCEEDED(_factory.As(&factory6)) &&
        SUCCEEDED(factory6->CreateFontCollectionFromFontSet(fontSet.Get(), DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC,
                                                            &collection2))) {
        _collection = collection2.Get();
    } else {
        ComPtr<IDWriteFontCollection1> legacyCollection;
        if (FAILED(_factory3->CreateFontCollectionFromFontSet(fontSet.Get(), &legacyCollection))) {
            reset();
            return false;
        }
        _collection = legacyCollection.Get();
    }

    _interfaceFamily = familyName(_collection.Get(), L"Bricolage Grotesque", L"Bricolage");
    _monospaceFamily = familyName(_collection.Get(), L"JetBrains Mono", L"JetBrains");
    if (_interfaceFamily.empty() || _monospaceFamily.empty()) {
        reset();
        return false;
    }
    return true;
}

} // namespace ot::gfx
