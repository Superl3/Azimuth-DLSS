// Camera convention from the uploaded, GPU-validated FH2 diagnostic.
// The static-stencil reprojection check validated only those sampled pixels.
using namespace DirectX;
void sl_matrix(sl::float4x4 &out,FXMMATRIX m){
    XMFLOAT4X4 x;XMStoreFloat4x4(&x,m);
    for(unsigned i=0;i<4;++i)out.setRow(i,{x.m[i][0],x.m[i][1],x.m[i][2],x.m[i][3]});
}
sl::float3 sl_vector(FXMVECTOR v){return {XMVectorGetX(v),XMVectorGetY(v),XMVectorGetZ(v)};}
bool camera_matrix_finite(FXMMATRIX m){
    XMFLOAT4X4 value;XMStoreFloat4x4(&value,m);
    for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col)
        if(!std::isfinite(value.m[row][col]))return false;
    return true;
}
bool camera_constants(const Packet &p,sl::Constants &c,bool reset,const char **reason=nullptr){
    auto reject=[&](const char *value){if(reason)*reason=value;return false;};
    if(reason)*reason="none";
    if(!p.camera.fence.done())return reject("camera_fence");
    if(!p.camera_rb)return reject("camera_readback_missing");
    const D3D12_RANGE read{0,256},empty{0,0};void *ptr=nullptr;
    if(FAILED(p.camera_rb->Map(0,&read,&ptr)))return reject("camera_map");
    float x[64];std::memcpy(x,ptr,sizeof(x));p.camera_rb->Unmap(0,&empty);
    for(unsigned i=13;i<61;++i)if(!std::isfinite(x[i]))return reject("camera_nonfinite");
    float sx=x[29],sy=x[34],zs=x[39],zo=x[40];
    if(sx<=0||sy<=0||zs<=1||zo>=0||std::abs(x[43]-1)>.0001f||std::abs(x[44])>.0001f)return reject("camera_projection");
    const float expected_aspect=(ow&&oh)?(float(ow)/float(oh)):2.4f;
    if(std::abs(sy/sx-expected_aspect)>.005f)return reject("camera_aspect");
    XMFLOAT4X4 a,b,d;std::memcpy(&a,x+13,sizeof(a));std::memcpy(&b,x+29,sizeof(b));std::memcpy(&d,x+45,sizeof(d));
    auto view=XMMatrixTranspose(XMLoadFloat4x4(&a)),clip=XMMatrixTranspose(XMLoadFloat4x4(&b)),prior=XMLoadFloat4x4(&d);
    if(!azowned::camera_view_determinant_valid(XMVectorGetX(XMMatrixDeterminant(view))))return reject("camera_view_matrix");
    if(!azowned::camera_prior_determinant_valid(XMVectorGetX(XMMatrixDeterminant(prior))))return reject("camera_prior_matrix");
    auto world=XMMatrixInverse(nullptr,view);
    auto clip_inverse=XMMatrixInverse(nullptr,clip),prior_inverse=XMMatrixInverse(nullptr,prior);
    if(!camera_matrix_finite(world)||!camera_matrix_finite(clip_inverse)||!camera_matrix_finite(prior_inverse))return reject("camera_inverse_nonfinite");
    sl_matrix(c.cameraViewToClip,clip);sl_matrix(c.clipToCameraView,clip_inverse);
    sl_matrix(c.clipToLensClip,XMMatrixIdentity());sl_matrix(c.clipToPrevClip,prior);sl_matrix(c.prevClipToClip,prior_inverse);
    c.cameraRight=sl_vector(world.r[0]);c.cameraUp=sl_vector(world.r[1]);c.cameraFwd=sl_vector(world.r[2]);c.cameraPos=sl_vector(world.r[3]);
    c.jitterOffset={p.jitter_x,p.jitter_y};c.cameraPinholeOffset={0,0};c.mvecScale={1,1};c.cameraNear=-zo/zs;c.cameraFar=-zo/(zs-1);
    c.cameraFOV=2*std::atan(1/sy);c.cameraAspectRatio=sy/sx;
    c.depthInverted=sl::Boolean::eFalse;c.cameraMotionIncluded=sl::Boolean::eTrue;c.motionVectors3D=sl::Boolean::eFalse;
    c.motionVectorsJittered=sl::Boolean::eFalse;c.motionVectorsDilated=sl::Boolean::eFalse;c.reset=reset?sl::Boolean::eTrue:sl::Boolean::eFalse;
    if(!std::isfinite(c.cameraNear)||!std::isfinite(c.cameraFar)||c.cameraFar<=c.cameraNear)return reject("camera_clip_range");
    return true;
}
