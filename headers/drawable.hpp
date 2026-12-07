#ifndef DRAWABLE_H
#define DRAWABLE_H

#include "graphics_renderer.hpp"

class IDrawable {
public:
    virtual ~IDrawable() = default;
    
    // Entities now draw themselves using the provided renderer interface
    virtual void draw(IGraphicsRenderer& renderer) const = 0;
};

#endif