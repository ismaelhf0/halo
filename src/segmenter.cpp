#include "segmenter.h"

#include <opencv2/imgproc.hpp>

bool Segmenter::load(const std::vector<uchar> &model, std::string *error) {
    try {
        m_net = cv::dnn::readNetFromTFLite(model);
    } catch (const cv::Exception &e) {
        if (error)
            *error = e.what();
        m_net = {};
        return false;
    }
    if (m_net.empty()) {
        if (error)
            *error = "the model is empty";
        return false;
    }
    m_net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
    return true;
}

cv::Mat Segmenter::run(const cv::Mat &bgr) {
    // Shrunk with area averaging first: blobFromImage's own resize samples,
    // which turns a 1280-wide frame's detail into noise at 256.
    cv::resize(bgr, m_small, cv::Size(256, 144), 0, 0, cv::INTER_AREA);
    // RGB scaled to 0..1, as NCHW (OpenCV's TFLite reader takes it so).
    const cv::Mat blob = cv::dnn::blobFromImage(m_small, 1.0 / 255, cv::Size(), cv::Scalar(), true, false, CV_32F);
    m_net.setInput(blob);
    const cv::Mat out = m_net.forward();  // [1, 1, 144, 256]: the person, 0..1
    return cv::Mat(out.size[2], out.size[3], CV_32F, const_cast<float *>(out.ptr<float>())).clone();
}
