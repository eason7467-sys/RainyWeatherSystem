#include "PuddleMaskAsset.h"
bool UPuddleMaskAsset::IsValidMask() const
{
    return ((FormatVersion == 1 && !bMeshUV) || (FormatVersion == 2 && bMeshUV && UVChannel>=0 && UVChannel<8 && PaintMesh)) && (Resolution == 1024 || Resolution == 2048 || Resolution == 4096)
        && Pixels.Num() == Resolution * Resolution && !MinXY.ContainsNaN() && !SizeXY.ContainsNaN()
        && SizeXY.X > 0 && SizeXY.Y > 0;
}
