"""The media type and the file extension of the image formats the pictures plan (step 5) writes, from the IANA media type registry (fetched 2026-11-13, saved in
iana-media-types-image-2026-11-13.csv and iana-image-<subtype>-2026-11-13.html).  Shared by the references of the APIC frame, the APE cover
item and the PICTURE block.

HEIF: IANA registers image/heif (any coding format) and image/heic (a file of the brand heic, heix, heim or heis, hence HEVC coded).  The owner's decision of
2026-11-13: the HEVC brands give image/heic, the brand mif1 gives image/heif.  The extension of both is `heic` and `heif` respectively."""

# format name -> (media type, extension)
MEDIA = {
    "jpeg": ("image/jpeg", "jpg"),
    "png": ("image/png", "png"),
    "gif": ("image/gif", "gif"),
    "bmp": ("image/bmp", "bmp"),
    "tiff": ("image/tiff", "tif"),
    "webp": ("image/webp", "webp"),
    "avif": ("image/avif", "avif"),
    "heif": ("image/heif", "heif"),   # brand mif1
    "heic": ("image/heic", "heic"),   # brands heic, heix, heim, heis
}
HEIF_BRANDS = {"heic": "heic", "heix": "heic", "heim": "heic", "heis": "heic", "mif1": "heif"}


def mime(fmt):
    return MEDIA[fmt][0]


def extension(fmt):
    return MEDIA[fmt][1]


def format_of_brand(brand):
    return HEIF_BRANDS[brand]
