"""Run directly with python3 -B to test the optional CPU experiment."""
import unittest

import torch

from tcn import Encoder, batch, experiment, objective


class EncoderTest(unittest.TestCase):
    def setUp(self):
        torch.manual_seed(7)
        torch.set_num_threads(2)
        self.short = [[.3, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0],
                      [0, .4, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, .7, 0]]
        self.train = batch([self.short, self.short * 3, self.short * 2])

    def test_padding_independence(self):
        model = Encoder()
        alone, _ = model(*batch([self.short]))
        together, _ = model(*self.train)
        self.assertEqual(alone.shape, (1, 4))
        torch.testing.assert_close(alone[0], together[0])

    def test_missing_velocity(self):
        x, valid = self.train
        x[:, 0] = 0
        x[:, 6] = 0
        model = Encoder()
        loss = objective(model, x, valid, True)
        loss.backward()
        for parameter in model.parameters():
            self.assertTrue(torch.isfinite(parameter.grad).all())

    def test_query_cannot_change_training(self):
        a = experiment(self.train, self.train, 17, True)[1][0]
        b = experiment(self.train, batch([self.short]), 17, True)[1][0]
        torch.testing.assert_close(torch.tensor(a), torch.tensor(b))


if __name__ == "__main__":
    unittest.main()
