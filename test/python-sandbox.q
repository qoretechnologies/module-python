# A sandbox for trusted Python fixtures. Python cannot enforce Qore's filesystem or network policies
# (including bind), so an uncontrolled API grant alone is insufficient (qore#7832, qore#9158).
SandboxManager sub python_test_sandbox() {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    sm.setNetworkBindDefaultPolicy(True);
    sm.setUncontrolledApiPolicy(True);
    return sm;
}
