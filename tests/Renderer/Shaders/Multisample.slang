// Draws one flat-coloured triangle for the multisampling tests (see MultisampleTests.cpp).

struct Constants {
   // Linear colour; its alpha is the coverage under alpha to coverage.
   float4 color;
   // 0: a triangle over the whole target. 1: the half of the target below its diagonal, whose
   // edge crosses pixels at every position, for anti-aliasing to show on.
   uint shape;
};

[[vk::push_constant]] ConstantBuffer<Constants> g_Constants : register(b0, space0);

[shader("vertex")]
float4 VertexMain(uint vertexId : SV_VertexID) : SV_Position {
   // As in ToneMap.slang: (-1, -1), (3, -1) and (-1, 3) cover the whole target.
   float2 position = float2((vertexId << 1) & 2, vertexId & 2) * 2.0 - 1.0;
   if (g_Constants.shape == 1) {
      // (-1, -1), (1, -1) and (-1, 1): the edge between the last two is the diagonal.
      position = float2((vertexId << 1) & 2, vertexId & 2) - 1.0;
   }
   // Depth 0.5, in front of the cleared 0 under reversed-Z.
   return float4(position, 0.5, 1.0);
}

[shader("fragment")]
float4 FragmentMain(float4 position : SV_Position) : SV_Target {
   return g_Constants.color;
}
