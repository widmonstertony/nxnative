#pragma once
// The host fits the presented image before this step. Expand it uniformly;
// the picture, not the controls, is clipped. Touches use the new game rect.
static inline CGRect tt_aspect_cover(CGRect fit, CGRect slot) {
    if (CGRectIsEmpty(fit) || CGRectIsEmpty(slot)) return fit;
    CGFloat k = fmax(slot.size.width / fit.size.width, slot.size.height / fit.size.height);
    CGFloat w = fit.size.width * k, h = fit.size.height * k;
    return CGRectMake(CGRectGetMidX(slot) - w * .5, CGRectGetMidY(slot) - h * .5, w, h);
}
