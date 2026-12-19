#include "segmenter.h"

bool Segmenter::load(const std::vector<uchar> &model, std::string *error) {
    try {
        m_net = cv::dnn::readNetFromONNX(model);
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
    constexpr int size = 192;
    // PP-HumanSeg takes RGB scaled to -1..1, as NCHW.
    const cv::Mat blob = cv::dnn::blobFromImage(bgr, 1.0 / 127.5, cv::Size(size, size),
                                                cv::Scalar(127.5, 127.5, 127.5), true, false, CV_32F);
    m_net.setInput(blob);
    cv::Mat out = m_net.forward();  // [1, 2, H, W]: background and person logits

    const int h = out.size[2], w = out.size[3];
    const cv::Mat background(h, w, CV_32F, out.ptr<float>(0, 0));
    const cv::Mat person(h, w, CV_32F, out.ptr<float>(0, 1));
    // A softmax over two classes is the sigmoid of their difference.
    cv::Mat e;
    cv::exp(background - person, e);
    return 1.0 / (1.0 + e);
}
