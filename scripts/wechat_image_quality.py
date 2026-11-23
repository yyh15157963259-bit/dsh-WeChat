"""Image quality/cache decisions; thumbnails are provisional, never permanent."""
RESOLVER_VERSION = 4
STICKER_PREVIEW_VERSION = 1


def cache_usable(result, age):
    if result.get('resolverVersion') != RESOLVER_VERSION:
        return False
    quality = result.get('sourceQuality')
    if quality == 'sticker':
        return (result.get('original', {}).get('frames', 1) <= 1
                or result.get('stickerPreviewVersion') == STICKER_PREVIEW_VERSION)
    return quality == 'full' and 0 <= age < 300 or quality == 'thumbnail' and 0 <= age < 5


def candidate_rank(width, height, thumbnail):
    return (not thumbnail, width * height, min(width, height))
