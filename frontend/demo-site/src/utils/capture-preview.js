/**
 * Match a list thumbnail to its full-size stage output without dropping the
 * output/page suffix. TIFF finals use the same page's browser-renderable color
 * or page output instead; never substitute a thumbnail or another page.
 * @template {{assetId: string, kind: string, contentType: string, url: string, downloadUrl: string, path: string}} T
 * @param {T[]} assets
 * @param {string} displayKind
 * @param {string} [displayAssetId]
 * @returns {T | undefined}
 */
export function findFullSizeCaptureAsset(assets, displayKind, displayAssetId = '') {
  // Enhancement workflows may return several full-size outputs all named
  // "final". Their identity, rather than kind alone, selects the clicked page.
  if (!displayKind.includes('_thumbnail') && displayAssetId) {
    return assets.find((item) => item.assetId === displayAssetId && item.kind === displayKind &&
      (item.url || item.downloadUrl) && isRenderableCaptureAsset(item));
  }
  const match = /^(final|color_processed|page_processed|original)(?:_thumbnail)?(_.*)?$/.exec(displayKind);
  if (!match) return undefined;
  const [, stage, suffix = ''] = match;
  const stages = stage === 'final' ? ['final', 'color_processed', 'page_processed'] : [stage];
  for (const candidate of stages) {
    const asset = assets.find((item) => item.kind === `${candidate}${suffix}` &&
      (item.url || item.downloadUrl) && isRenderableCaptureAsset(item));
    if (asset) return asset;
  }
  return undefined;
}

function isRenderableCaptureAsset(asset) {
  const contentType = asset.contentType.toLowerCase().split(';')[0].trim();
  if (contentType) {
    return ['image/jpeg', 'image/jpg', 'image/png', 'image/webp', 'image/gif', 'image/bmp'].includes(contentType);
  }
  // Older payloads may omit content_type; reject known non-browser formats.
  return !/\.(?:tiff?|pdf|ofd)(?:[?#]|$)/i.test(asset.path || asset.url || asset.downloadUrl);
}
