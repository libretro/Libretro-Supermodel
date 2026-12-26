/* A fragment's colour from its interpolated attributes */
layout(location = 0) out vec4 out0;

/* Reverse z in [0, 1]. With LOG_DEPTH a logarithm of it: the depth buffer is
 * fixed point there. */
float StoredDepth(float z)
{
   if (HAS(BIT_LAYERED))
      z *= 1.0 + 1.0 / 512.0;
#ifdef LOG_DEPTH
   z = (z > 0.0) ? log2(z) * (1.0 / 40.0) + 1.0 : 0.0;
#endif
   return clamp(z, 0.0, 1.0);
}

float Sqr(float a)
{
   return a * a;
}

/* The nearest edge of the polygon, within a pixel along x (a steep one) or y (a
 * shallow one) */
float nearest = 1.0;
bool nearestX = false;

/* @at: a linear function that is 0 on the edge, and its slope from one pixel to
 * the next */
void NearEdge(float at, vec2 slope)
{
   bool x      = abs(slope.x) >= abs(slope.y);
   float along = x ? slope.x : slope.y;
   float off   = (abs(along) > 1e-20) ? -at / along : 1.0;

   if (abs(off) < abs(nearest))
   {
      nearest  = off;
      nearestX = x;
   }
}

/* As the Real3D: a translucent pixel is only drawn on the half of a checkerboard
 * that its translucency pattern has. Highlights can make one opaque. */
bool IsOtherHalf(vec2 fragCoord)
{
   return ((int(fragCoord.x) + int(fragCoord.y)) & 1) != (HAS(BIT_SECOND_LAYER) ? 1 : 0);
}

/* Whether that is so before the texture and the light are known */
bool IsLeftOut(float alpha, vec2 fragCoord)
{
   return alpha < 0.999 && !HAS(BIT_SPECULAR) && IsOtherHalf(fragCoord);
}

void ShadeFragment(vec3 viewVertex, vec3 viewNormal, vec2 texCoord, vec4 colour, float fixedShade, float lodBase, vec2 fragCoord, float w)
{
   vec4 colData = colour;
   vec4 tex1    = vec4(1.0);
   vec4 final;
   float fog    = draw.params.z * clamp(view.fogColour.w + -viewVertex.z * view.fogParams.x, 0.0, 1.0);
   float range  = 0.0;
   float enable, ellipse, d;

   if (HAS(BIT_TEXTURED))
      tex1 = GetTextureValue(texCoord, lodBase, w);

   if (view.spotRange.z > 0.0 && !HAS(BIT_LIGHTING))
   {
      /* luminous polygons on step 1.5 */
      if (HAS(BIT_FIXED_SHADING))
         colData.rgb *= 1.0 + fixedShade + view.viewMisc.x;
      else
         colData.rgb *= 1.5;
   }
   final = tex1 * colData;
   if (final.a < (1.0 / 32.0) || IsLeftOut(final.a, fragCoord))
      discard;

   {
      vec2 e  = (fragCoord - view.spotEllipse.xy) / view.spotEllipse.zw;
      ellipse = max(0.0, 1.0 - (e.x * e.x + e.y * e.y));
   }
   enable = step(view.spotRange.x, -viewVertex.z);
   if (view.spotRange.y != 0.0)
   {
      float ext = abs(view.spotRange.y);
      d     = min(view.spotRange.x + ext + viewVertex.z, 0.0);
      range = 1.0 / Sqr(d * (1.0 / (1.0 + ext)) - 1.0);
      range *= enable;
   }

   if (HAS(BIT_LIGHTING))
   {
      vec3 light;
      float sun = HAS(BIT_FIXED_SHADING) ? fixedShade : dot(view.sunVector.xyz, viewNormal);
      sun = clamp(sun, -1.0, 1.0);
      /* translucent polygons are always clamped */
      if (view.spotColour.w > 0.0 || final.a < 0.999)
         sun = max(sun, 0.0);
      light  = vec3(sun * view.sunVector.w + view.viewMisc.x);
      light += view.spotColour.rgb * (range * ellipse);
      if (view.spotRange.w > 0.0)
         light = min(light, vec3(1.0));
      final.rgb *= light;

      if (HAS(BIT_SPECULAR))
      {
         float specular;
         if (HAS(BIT_SMOOTH))
         {
            int s = SHININESS;
            specular  = pow(max(0.0, sun), (s == 0) ? 8.0 : ((s == 1) ? 16.0 : ((s == 2) ? 32.0 : 64.0)));
            specular *= (s <= 1) ? 1.6 : ((s == 2) ? 2.4 : 3.2);
         }
         else
         {
            vec3 r   = reflect(-view.sunVector.xyz, viewNormal);
            specular = max(0.0, r.z);
         }
         specular *= draw.params.w;
         specular *= view.sunVector.w;
         if (colData.a < 1.0)
            final.a = min(max(final.a, specular), 1.0);
         final.rgb += vec3(specular);
      }
   }
   final.rgb = min(final.rgb, vec3(1.0));
   final.rgb = mix(final.rgb,
         view.fogColour.rgb * view.fogParams.z
         + view.spotFogColour.rgb * view.fogParams.y * view.fogColour.rgb * (enable * ellipse),
         fog);

   /* composite.frag mixes a translucent pixel with its neighbours, which have what is behind it. All alphas are halved: up to
    * 126 of 255 is a translucent pixel's, 127 is opaque, and from 128 on is that
    * of the fog behind everything. With anti-aliased edges that is up to 191, and
    * from 192 on are opaque pixels less than one from an edge: which way it is,
    * on which side, and how far in 16 steps. */
   if (HAS(BIT_SPECULAR) && final.a < 0.999 && IsOtherHalf(fragCoord))
      discard;
   if (final.a >= 0.999 && view.viewMisc.w > 0.0 && abs(nearest) < 1.0)
      final.a = (192.0 + (nearestX ? 32.0 : 0.0) + ((nearest > 0.0) ? 16.0 : 0.0) + floor(abs(nearest) * 16.0)) / 255.0;
   else
      final.a *= 127.0 / 255.0;
   out0 = final;
}
