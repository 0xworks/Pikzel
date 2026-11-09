// Draws coloured lines over the scene, for debug views such as the skeleton view.
//
// Lines come in world space, two vertices each, and are drawn without depth testing so that
// what they show is never hidden by the meshes around it.
//
// The register spaces must match the lines pipeline in SceneRenderer.cpp:
//
//   space0  push constants  (b0)   the view-projection

struct LinesConstants {
   float4x4 viewProjection;
};

[[vk::push_constant]] ConstantBuffer<LinesConstants> g_Constants : register(b0, space0);

struct VertexInput {
   [[vk::location(0)]] float3 position : POSITION;
   // Linear, with alpha.
   [[vk::location(1)]] float4 color : COLOR;
};

struct VertexOutput {
   float4 position : SV_Position;
   float4 color : COLOR;
};

[shader("vertex")]
VertexOutput VertexMain(VertexInput input) {
   VertexOutput output;
   output.position = mul(float4(input.position, 1.0), g_Constants.viewProjection);
   output.color = input.color;
   return output;
}

[shader("fragment")]
float4 FragmentMain(VertexOutput input) : SV_Target {
   return input.color;
}
